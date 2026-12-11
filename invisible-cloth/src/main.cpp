#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <chrono>
#include <cctype>
#include <fstream>
#include <filesystem>
#include <cstdint>
#include <cstdio>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

struct RGB { std::uint8_t r{}, g{}, b{}; };
struct HSV { float h{}, s{}, v{}; };
struct Options {
    std::string device = "/dev/video0";
    std::string color = "#00ff00";
    int width = 1280;
    int height = 720;
    int fps = 30;
    float hueTolerance = 18.0f;
    float softness = 12.0f;       // degrees beyond hueTolerance
    float minSaturation = 0.16f;
    float despill = 0.55f;
    float temporal = 0.30f;       // previous-mask contribution
    int feather = 1;
    bool noDisplay = false;
    int maxFrames = 0;
    std::string inputRgb, outputRgb;
    bool firstFrameBackground = false;
};

static void usage() {
    std::cout <<
      "Invisible Cloth - real-time chroma key (Linux + FFmpeg)\n\n"
      "Usage: invisible_cloth --camera /dev/video0 [options]\n\n"
      "Options:\n"
      "  --camera PATH       V4L2 camera device (default /dev/video0)\n"
      "  --width N           Capture width (default 1280)\n"
      "  --height N          Capture height (default 720)\n"
      "  --fps N             Capture frame rate (default 30)\n"
      "  --color '#RRGGBB'   Cloth color (default #00ff00)\n"
      "  --hue N             Hue tolerance in degrees (default 18)\n"
      "  --soft N            Hue transition width in degrees (default 12)\n"
      "  --min-sat N         Minimum saturation, 0..1 (default 0.16)\n"
      "  --feather N         Mask blur radius, 0..8 (default 1)\n"
      "  --despill N         Key-color spill reduction, 0..1 (default 0.55)\n"
      "  --temporal N        Previous-mask weight, 0..0.9 (default 0.30)\n"
      "  --no-display        Process frames without opening ffplay (testing)\n"
      "  --input-rgb PATH    Read packed RGB24 frames from a file instead of FFmpeg\n"
      "  --output-rgb PATH   Save packed RGB24 output frames (no container)\n"
      "  --first-frame-background  Use the first input frame as the clean plate\n"
      "  --frames N          Stop after N frames (testing)\n\n"
      "Controls while running:\n"
      "  b  capture/recapture clean background (do this with the scene empty)\n"
      "  r  clear background and temporal mask\n"
      "  q  quit\n";
}

static RGB parseHex(const std::string& s) {
    if (s.size() != 7 || s[0] != '#' || !std::all_of(s.begin()+1, s.end(), [](unsigned char c){ return std::isxdigit(c); })) throw std::runtime_error("Color must be #RRGGBB");
    auto byte = [&](std::size_t i) { return static_cast<std::uint8_t>(std::stoul(s.substr(i, 2), nullptr, 16)); };
    return {byte(1), byte(3), byte(5)};
}

static int parseInt(const std::string& s) {
    std::size_t n = 0; const int value = std::stoi(s, &n);
    if (n != s.size()) throw std::runtime_error("Invalid integer: " + s);
    return value;
}
static float parseFloat(const std::string& s) {
    std::size_t n = 0; const float value = std::stof(s, &n);
    if (n != s.size() || !std::isfinite(value)) throw std::runtime_error("Invalid number: " + s);
    return value;
}
static Options parseArgs(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--help" || a == "-h") { usage(); std::exit(0); }
        if (a == "--first-frame-background") { o.firstFrameBackground = true; continue; }
        if (a == "--no-display") { o.noDisplay = true; continue; }
        if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a);
        const std::string v = argv[++i];
        if (a == "--camera") o.device = v;
        else if (a == "--input-rgb") o.inputRgb = v;
        else if (a == "--output-rgb") o.outputRgb = v;
        else if (a == "--width") o.width = parseInt(v);
        else if (a == "--height") o.height = parseInt(v);
        else if (a == "--fps") o.fps = parseInt(v);
        else if (a == "--color") o.color = v;
        else if (a == "--hue") o.hueTolerance = parseFloat(v);
        else if (a == "--soft") o.softness = parseFloat(v);
        else if (a == "--min-sat") o.minSaturation = parseFloat(v);
        else if (a == "--feather") o.feather = parseInt(v);
        else if (a == "--despill") o.despill = parseFloat(v);
        else if (a == "--temporal") o.temporal = parseFloat(v);
        else if (a == "--frames") o.maxFrames = parseInt(v);
        else throw std::runtime_error("Unknown option: " + a);
    }
    if (o.width <= 0 || o.height <= 0 || o.width > 7680 || o.height > 4320 || o.fps <= 0 || o.fps > 240 ||
        o.hueTolerance <= 0 || o.hueTolerance > 180 || o.softness < 0 || o.softness > 180 ||
        o.minSaturation < 0 || o.minSaturation > 1 || o.feather < 0 || o.feather > 8 ||
        o.despill < 0 || o.despill > 1 || o.temporal < 0 || o.temporal > 0.9f || o.maxFrames < 0)
        throw std::runtime_error("One or more options are outside their valid range");
    if (!o.inputRgb.empty() && !o.outputRgb.empty()) {
        std::error_code ec;
        if (o.inputRgb == o.outputRgb || std::filesystem::equivalent(o.inputRgb, o.outputRgb, ec))
            throw std::runtime_error("Input and output paths must differ");
    }
    (void)parseHex(o.color);
    return o;
}

static HSV toHSV(RGB p) {
    const float r = p.r / 255.0f, g = p.g / 255.0f, b = p.b / 255.0f;
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    float h = 0.0f;
    if (d > 1e-6f) {
        if (mx == r) h = 60.0f * std::fmod((g - b) / d, 6.0f);
        else if (mx == g) h = 60.0f * ((b - r) / d + 2.0f);
        else h = 60.0f * ((r - g) / d + 4.0f);
    }
    if (h < 0) h += 360.0f;
    return {h, mx <= 1e-6f ? 0.0f : d / mx, mx};
}

static float hueDistance(float a, float b) {
    const float d = std::fabs(a - b);
    return std::min(d, 360.0f - d);
}
static float smoothstep(float a, float b, float x) {
    if (std::fabs(b - a) < 1e-7f) return x < a ? 0.0f : 1.0f;
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static void blurMask(const std::vector<float>& src, std::vector<float>& tmp,
                     std::vector<float>& dst, int w, int h, int radius) {
    if (radius == 0) { dst = src; return; }
    #pragma omp parallel for schedule(static)
    for (int y = 0; y < h; ++y) {
        const int row = y * w;
        float sum = 0.0f;
        for (int k = -radius; k <= radius; ++k) sum += src[static_cast<std::size_t>(row + std::clamp(k, 0, w - 1))];
        for (int x = 0; x < w; ++x) {
            tmp[static_cast<std::size_t>(row + x)] = sum / (2 * radius + 1);
            const int removeX = std::clamp(x - radius, 0, w - 1);
            const int addX = std::clamp(x + radius + 1, 0, w - 1);
            sum += src[static_cast<std::size_t>(row + addX)] - src[static_cast<std::size_t>(row + removeX)];
        }
    }
    // Tile columns so the vertical pass reads and writes contiguous row segments.
    constexpr int tile = 128;
    #pragma omp parallel for schedule(static)
    for (int base = 0; base < w; base += tile) {
        std::array<float, tile> sums{};
        const int count = std::min(tile, w - base);
        for (int k = -radius; k <= radius; ++k) {
            const int row = std::clamp(k, 0, h - 1) * w + base;
            for (int x = 0; x < count; ++x) sums[x] += tmp[row + x];
        }
        for (int y = 0; y < h; ++y) {
            const int row = y * w + base;
            const int remove = std::clamp(y - radius, 0, h - 1) * w + base;
            const int add = std::clamp(y + radius + 1, 0, h - 1) * w + base;
            for (int x = 0; x < count; ++x) {
                dst[row + x] = sums[x] / (2 * radius + 1);
                sums[x] += tmp[add + x] - tmp[remove + x];
            }
        }
    }
}

static bool readAll(int fd, std::uint8_t* data, std::size_t size) {
    std::size_t done = 0;
    while (done < size) {
        const ssize_t n = ::read(fd, data + done, size - done);
        if (n == 0) return false;
        if (n < 0) { if (errno == EINTR) continue; return false; }
        done += static_cast<std::size_t>(n);
    }
    return true;
}
static bool writeAll(int fd, const std::uint8_t* data, std::size_t size) {
    std::size_t done = 0;
    while (done < size) {
        const ssize_t n = ::write(fd, data + done, size - done);
        if (n < 0) { if (errno == EINTR) continue; return false; }
        done += static_cast<std::size_t>(n);
    }
    return true;
}

struct Child { pid_t pid = -1; int fd = -1; };
static Child startCapture(const Options& o) {
    int p[2]; if (pipe(p) != 0) throw std::runtime_error("pipe() failed for camera input");
    const pid_t pid = fork();
    if (pid < 0) { close(p[0]); close(p[1]); throw std::runtime_error("fork() failed for FFmpeg capture"); }
    if (pid == 0) {
        dup2(p[1], STDOUT_FILENO); close(p[0]); close(p[1]);
        if (o.device.rfind("lavfi:", 0) == 0) {
            const std::string source = o.device.substr(6);
            execlp("ffmpeg", "ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", source.c_str(),
                   "-an", "-sn", "-dn", "-f", "rawvideo", "-pix_fmt", "rgb24", "pipe:1", (char*)nullptr);
        } else {
            const std::string size = std::to_string(o.width) + "x" + std::to_string(o.height);
            execlp("ffmpeg", "ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error", "-fflags", "nobuffer", "-flags", "low_delay", "-f", "v4l2", "-framerate",
                   std::to_string(o.fps).c_str(), "-video_size", size.c_str(), "-i", o.device.c_str(),
                   "-an", "-sn", "-dn", "-f", "rawvideo", "-pix_fmt", "rgb24", "pipe:1", (char*)nullptr);
        }
        _exit(127);
    }
    close(p[1]); return {pid, p[0]};
}
static Child startDisplay(const Options& o) {
    int p[2]; if (pipe(p) != 0) throw std::runtime_error("pipe() failed for display output");
    const pid_t pid = fork();
    if (pid < 0) { close(p[0]); close(p[1]); throw std::runtime_error("fork() failed for ffplay"); }
    if (pid == 0) {
        dup2(p[0], STDIN_FILENO); close(p[0]); close(p[1]);
        const std::string size = std::to_string(o.width) + "x" + std::to_string(o.height);
        execlp("ffplay", "ffplay", "-hide_banner", "-loglevel", "error", "-window_title", "Invisible Cloth - Live",
               "-fflags", "nobuffer", "-flags", "low_delay", "-framedrop", "-f", "rawvideo", "-pixel_format", "rgb24",
               "-video_size", size.c_str(), "-framerate", std::to_string(o.fps).c_str(), "-i", "pipe:0", (char*)nullptr);
        _exit(127);
    }
    close(p[0]); return {pid, p[1]};
}
static void stopChild(Child& c) {
    if (c.pid > 0) {
        // FFmpeg can be blocked writing to a full pipe; force-stop it before closing the pipe.
        kill(c.pid, SIGKILL);
        int status = 0;
        while (waitpid(c.pid, &status, 0) < 0 && errno == EINTR) {}
        c.pid = -1;
    }
    if (c.fd >= 0) { close(c.fd); c.fd = -1; }
}

class TerminalInput {
    termios old_{};
    bool changed_ = false;
    int ttyFd_ = -1;
    int oldFlags_ = -1;
public:
    TerminalInput() {
        // Read controls from the controlling terminal, not stdin. stdin may be
        // redirected or inherited by a child process such as FFmpeg/ffplay.
        ttyFd_ = ::open("/dev/tty", O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (ttyFd_ < 0) return;

        if (tcgetattr(ttyFd_, &old_) == 0) {
            termios t = old_;
            t.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));
            t.c_cc[VMIN] = 0;
            t.c_cc[VTIME] = 0;
            changed_ = tcsetattr(ttyFd_, TCSANOW, &t) == 0;
        }
        oldFlags_ = fcntl(ttyFd_, F_GETFL, 0);
        if (oldFlags_ >= 0) fcntl(ttyFd_, F_SETFL, oldFlags_ | O_NONBLOCK);
    }
    ~TerminalInput() {
        if (ttyFd_ >= 0) {
            if (changed_) tcsetattr(ttyFd_, TCSANOW, &old_);
            if (oldFlags_ >= 0) fcntl(ttyFd_, F_SETFL, oldFlags_);
            ::close(ttyFd_);
        }
    }
    bool available() const { return ttyFd_ >= 0; }
    char pollKey() const {
        if (ttyFd_ < 0) return '\0';
        char c;
        return ::read(ttyFd_, &c, 1) == 1 ? c : '\0';
    }
};

int main(int argc, char** argv) try {
    const Options o = parseArgs(argc, argv);
    const std::size_t pixels = static_cast<std::size_t>(o.width) * o.height;
    const std::size_t bytes = pixels * 3;
    std::vector<std::uint8_t> frame(bytes), output(bytes);
    std::vector<RGB> background;
    std::vector<float> mask(pixels, 1.0f), previousMask(pixels, 1.0f), temp(pixels), blurred(pixels);
    const RGB keyRgb = parseHex(o.color);
    const HSV key = toHSV(keyRgb);

    // Ignore SIGPIPE so a closed ffplay window becomes a clean error instead of terminating abruptly.
    std::signal(SIGPIPE, SIG_IGN);
    std::ifstream input;
    std::ofstream recorded;
    if (!o.inputRgb.empty()) {
        input.open(o.inputRgb, std::ios::binary);
        if (!input) throw std::runtime_error("Cannot open RGB input: " + o.inputRgb);
    }
    if (!o.outputRgb.empty()) {
        recorded.open(o.outputRgb, std::ios::binary | std::ios::trunc);
        if (!recorded) throw std::runtime_error("Cannot open RGB output: " + o.outputRgb);
    }
    Child capture, display;
    struct Cleanup { Child& a; Child& b; ~Cleanup(){ stopChild(b); stopChild(a); } } cleanup{capture, display};
    if (o.inputRgb.empty()) capture = startCapture(o);
    if (!o.noDisplay) display = startDisplay(o);
    TerminalInput terminal;

    std::cout << "Input: " << (o.inputRgb.empty() ? o.device : o.inputRgb) << "  " << o.width << 'x' << o.height << " @ " << o.fps << " FPS\n"
              << "Key color: " << o.color << "\n"
              << "Point camera at the EMPTY scene and press [b] to capture the clean background.\n"
              << "Then enter the frame wearing the key-colored cloth. [b] recaptures, [r] resets, [q] quits.\n"
              << (o.noDisplay ? "Headless mode.\n" : "Keep the camera fixed. The live window is opened by ffplay.\n")
              << (o.firstFrameBackground ? "First frame will be captured automatically.\n" : "")
              << (terminal.available() ? "Keyboard input: controlling terminal (/dev/tty).\n" : "WARNING: no controlling terminal; keyboard controls unavailable.\n") << std::flush;

    bool running = true;
    long long frameNumber = 0, compositedFrames = 0;
    double compositorSeconds = 0.0;
    bool failed = false;
    auto captureBackground = [&] {
        background.resize(pixels);
        #pragma omp parallel for schedule(static)
        for (long long i = 0; i < static_cast<long long>(pixels); ++i) {
            const std::size_t j = static_cast<std::size_t>(i) * 3;
            background[static_cast<std::size_t>(i)] = {frame[j], frame[j+1], frame[j+2]};
        }
        std::fill(previousMask.begin(), previousMask.end(), 1.0f);
        std::cout << "Captured clean background at frame " << frameNumber << ".\n" << std::flush;
    };
    while (running) {
        if (!o.inputRgb.empty()) {
            input.read(reinterpret_cast<char*>(frame.data()), static_cast<std::streamsize>(bytes));
            if (!input) {
                if (input.gcount() != 0 || !input.eof()) { std::cerr << "Incomplete RGB frame or input error.\n"; failed = true; }
                break;
            }
        } else if (!readAll(capture.fd, frame.data(), bytes)) {
            std::cerr << "Camera stream ended. Check the device, permissions, and supported resolution.\n";
            failed = true;
            break;
        }
        ++frameNumber;
        if (frameNumber == 1 && o.firstFrameBackground) captureBackground();
        for (char c = terminal.pollKey(); c != '\0'; c = terminal.pollKey()) {
            if (c == 'q' || c == 'Q' || c == 27) running = false;
            else if (c == 'b' || c == 'B') {
                captureBackground();
            } else if (c == 'r' || c == 'R') {
                background.clear();
                std::fill(previousMask.begin(), previousMask.end(), 1.0f);
                std::cout << "Background and temporal mask cleared. Press [b] to capture again.\n" << std::flush;
            }
        }
        if (!running) break;

        if (background.empty()) {
            output = frame; // Until the clean plate is captured, display the camera unchanged.
        } else {
            const auto begin = std::chrono::steady_clock::now();
            #pragma omp parallel for schedule(static)
            for (long long i = 0; i < static_cast<long long>(pixels); ++i) {
                const std::size_t idx = static_cast<std::size_t>(i);
                const std::size_t j = idx * 3;
                const HSV p = toHSV({frame[j], frame[j + 1], frame[j + 2]});
                const float hd = hueDistance(p.h, key.h);
                const float hueMatch = 1.0f - smoothstep(o.hueTolerance, o.hueTolerance + o.softness, hd);
                // Lower saturation threshold in darker pixels helps retain shaded cloth.
                const float satFloor = o.minSaturation * (0.55f + 0.45f * std::sqrt(std::max(p.v, 0.0f)));
                const float satMatch = smoothstep(satFloor * 0.45f, satFloor, p.s);
                const float keyStrength = std::clamp(hueMatch * satMatch, 0.0f, 1.0f);
                const float rawAlpha = 1.0f - keyStrength;
                mask[idx] = o.temporal * previousMask[idx] + (1.0f - o.temporal) * rawAlpha;
                previousMask[idx] = mask[idx]; // Do not feed spatial blur back into temporal history.
            }
            if (o.feather > 0) blurMask(mask, temp, blurred, o.width, o.height, o.feather);
            const auto& alpha = o.feather > 0 ? blurred : mask;

            #pragma omp parallel for schedule(static)
            for (long long i = 0; i < static_cast<long long>(pixels); ++i) {
                const std::size_t idx = static_cast<std::size_t>(i), j = idx * 3;
                const float a = std::clamp(alpha[idx], 0.0f, 1.0f);
                float r = frame[j] / 255.0f, g = frame[j + 1] / 255.0f, b = frame[j + 2] / 255.0f;
                // Despill only near keyed edges, preserving fully opaque foreground pixels.
                if (o.despill > 0.0f && a < 0.999f) {
                    const float strength = o.despill * (1.0f - a);
                    if (keyRgb.g >= keyRgb.r && keyRgb.g >= keyRgb.b) g -= strength * std::max(0.0f, g - std::max(r, b));
                    else if (keyRgb.r >= keyRgb.g && keyRgb.r >= keyRgb.b) r -= strength * std::max(0.0f, r - std::max(g, b));
                    else b -= strength * std::max(0.0f, b - std::max(r, g));
                }
                const RGB bg = background[idx];
                output[j]     = static_cast<std::uint8_t>(std::clamp(a * r + (1.0f - a) * (bg.r / 255.0f), 0.0f, 1.0f) * 255.0f + 0.5f);
                output[j + 1] = static_cast<std::uint8_t>(std::clamp(a * g + (1.0f - a) * (bg.g / 255.0f), 0.0f, 1.0f) * 255.0f + 0.5f);
                output[j + 2] = static_cast<std::uint8_t>(std::clamp(a * b + (1.0f - a) * (bg.b / 255.0f), 0.0f, 1.0f) * 255.0f + 0.5f);
            }
            compositorSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
            ++compositedFrames;
        }
        if (!o.outputRgb.empty()) {
            recorded.write(reinterpret_cast<const char*>(output.data()), static_cast<std::streamsize>(bytes));
            if (!recorded) throw std::runtime_error("RGB output write failed");
        }
        if (display.fd >= 0 && !writeAll(display.fd, output.data(), bytes)) {
            std::cerr << "Display pipe closed. Did you close the ffplay window?\n";
            break;
        }
        if (o.maxFrames > 0 && frameNumber >= o.maxFrames) break;
    }

    if (recorded.is_open()) { recorded.close(); if (!recorded) throw std::runtime_error("RGB output close failed"); }
    if (compositedFrames > 0 && compositorSeconds > 0)
        std::cout << "Compositor: " << compositedFrames << " frames, " << 1000*compositorSeconds/compositedFrames
                  << " ms/frame, " << compositedFrames/compositorSeconds << " processing FPS (excludes I/O).\n";
#ifdef _OPENMP
    std::cout << "Stopped after " << frameNumber << " frames. OpenMP threads: " << omp_get_max_threads() << ".\n";
#else
    std::cout << "Stopped after " << frameNumber << " frames (serial build).\n";
#endif
    return failed || frameNumber == 0 ? 1 : 0;
} catch (const std::exception& e) {
    std::cerr << "Error: " << e.what() << '\n';
    usage();
    return 1;
}
