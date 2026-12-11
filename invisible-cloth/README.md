# Invisible Cloth

**Real-time CPU-based invisibility cloak using C++20, FFmpeg and OpenMP.**

![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![Linux](https://img.shields.io/badge/platform-Linux-FCC624?logo=linux&logoColor=black)
![CMake](https://img.shields.io/badge/CMake-3.20%2B-064F8C?logo=cmake&logoColor=white)
![FFmpeg](https://img.shields.io/badge/FFmpeg-video-007808?logo=ffmpeg&logoColor=white)
![OpenMP](https://img.shields.io/badge/OpenMP-optional-blue)
![Compositing](https://img.shields.io/badge/compositing-CPU%20only-brightgreen)

Invisible Cloth is a lightweight chroma-key compositor for Linux that creates an invisibility-cloak effect from a live webcam feed. Capture an empty scene, then introduce fabric matching a configurable key color. The application replaces the matching regions with the corresponding pixels from the stored background.

All key detection, mask refinement and compositing are implemented directly in C++20. FFmpeg and ffplay handle video input and preview through raw RGB pipes. No OpenCV, machine-learning model or GPU-based compositing is required.

## Demonstration

![Side-by-side synthetic input and actual C++ composited output](docs/demo.gif)

*Left: a moving green fabric panel. Right: the actual output of the C++ compositor, using the first frame as the clean background. This is a reproducible synthetic scene, not webcam footage.*

[View the full-size still image](docs/demo.png) · [Regenerate the demonstration](#regenerate-the-demo)

## Contents

- [Demonstration](#demonstration)
- [Features](#features)
- [Requirements](#requirements)
- [Build](#build)
- [Quick start](#quick-start)
- [Controls](#controls)
- [Command-line options](#command-line-options)
- [Architecture](#architecture)
- [How it works](#how-it-works)
- [Performance and tuning](#performance-and-tuning)
- [Testing](#testing)
- [Project structure](#project-structure)
- [Troubleshooting](#troubleshooting)
- [Limitations](#limitations)

## Features

- Live webcam capture using Linux V4L2.
- Configurable HSV-based chroma keying with circular hue distance and soft transitions.
- Adaptive saturation filtering for shaded fabric.
- Temporal alpha smoothing and separable box-blur feathering.
- Dominant-channel color despill and clean-plate alpha compositing.
- Interactive background capture, recapture and reset.
- Optional OpenMP acceleration with a serial fallback.
- Low-delay FFmpeg capture and ffplay preview with frame dropping enabled.
- Synthetic input through FFmpeg's `lavfi` and headless execution for testing.
- Offline RGB24 input/output and automatic first-frame background capture.
- Compositor-only timing and throughput reporting.
- Cache-friendly tiled vertical blur and independent temporal history.
- Automated pixel-level regression tests.
- No external C++ computer-vision library dependencies.

## Requirements

| Dependency | Purpose |
| --- | --- |
| Linux | POSIX process/terminal APIs and V4L2 camera access |
| C++20 compiler | Build the application (e.g. GCC) |
| CMake 3.20+ | Configure and build |
| `ffmpeg` | Camera capture and synthetic video generation |
| `ffplay` | Live preview; not needed in headless mode |
| OpenMP | Optional multithreaded image processing |
| `v4l-utils` | Optional camera diagnostics |

### Arch Linux

```sh
sudo pacman -S --needed cmake gcc make ffmpeg v4l-utils
```

Ensure your account has access to the selected camera device. Depending on your system's device permissions, membership in the `video` group may be necessary. Log out and back in after any group membership change.

## Build

From the repository root:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

CMake automatically detects OpenMP and links it when available. Otherwise, the application builds with serial image processing.

The executable is `build/invisible_cloth`.

## Quick start

```sh
./build/invisible_cloth \
    --camera /dev/video0 \
    --width 1280 --height 720 --fps 30 \
    --color '#00ff00'
```

1. Position the webcam and keep the scene empty.
2. Press **`b` in the terminal** to capture the clean background.
3. Enter the scene with a green cloth. Key-colored regions are blended with the stored background.
4. Press `b` again with the scene empty to recapture the background, or `q` to exit.

The live preview appears in a separate ffplay window. Before capturing a background, the application passes the camera image through unchanged.

> [!TIP]
> Keep the camera fixed, use evenly lit saturated fabric, and lock exposure and white balance if your camera supports it. Avoid other objects with a similar hue.

### Blue cloth example

```sh
./build/invisible_cloth --camera /dev/video0 --color '#0066ff' --hue 15
```

## Controls

Keyboard input is read from the controlling terminal (`/dev/tty`), not the ffplay window or redirected standard input. Commands are handled as frames arrive.

| Key | Action |
| :---: | --- |
| `b` / `B` | Capture or replace the clean plate and reset the previous alpha mask |
| `r` / `R` | Clear the background and reset the previous alpha mask |
| `q` / `Q` / `Esc` | Quit |

When no controlling terminal is available, keyboard controls are disabled. Use `--first-frame-background` to capture an empty first frame automatically, and `--frames` for finite noninteractive runs.

## Command-line options

| Option | Default | Description / valid range |
| --- | --- | --- |
| `--camera PATH` | `/dev/video0` | V4L2 device or `lavfi:<filter>` source |
| `--width N` | `1280` | Frame width, 1–7680 pixels |
| `--height N` | `720` | Frame height, 1–4320 pixels |
| `--fps N` | `30` | Requested frame rate, 1–240 |
| `--color '#RRGGBB'` | `#00ff00` | RGB key color; saturated colors work best |
| `--hue N` | `18` | Hue tolerance, greater than 0 and at most 180 degrees |
| `--soft N` | `12` | Additional soft hue transition, 0–180 degrees |
| `--min-sat N` | `0.16` | Base saturation threshold, 0–1 |
| `--feather N` | `1` | Box-blur radius, 0–8 pixels |
| `--despill N` | `0.55` | Dominant-channel despill strength, 0–1 |
| `--temporal N` | `0.30` | Previous alpha-mask weight, 0–0.9 |
| `--no-display` | Off | Skip launching ffplay |
| `--input-rgb PATH` | Unset | Read packed RGB24 from a file instead of FFmpeg |
| `--output-rgb PATH` | Unset | Save packed RGB24 frames to a file (overwrites existing output) |
| `--first-frame-background` | Off | Capture the first frame as the clean plate |
| `--frames N` | `0` | Stop after N frames; 0 means no frame limit |
| `--help`, `-h` | — | Print usage and controls |

The numeric limits are accepted argument ranges, not guarantees that a webcam supports those modes.

## Architecture

```mermaid
flowchart TD
    A["V4L2 camera or lavfi source"] --> B["FFmpeg capture process"]
    B -->|RGB24 pipe| C["C++ frame buffer"]
    R["Offline RGB24 file"] --> C
    C --> D{"Clean plate available?"}
    C -->|Capture with b or first-frame flag| P["Stored background"]
    D -->|No| O["Output RGB frame"]
    D -->|Yes| E["HSV key detection"]
    E --> F["Temporal alpha smoothing"]
    F --> G["Separable box blur"]
    G --> H["Despill and alpha blending"]
    P --> H
    C --> H
    F --> M["Previous temporal mask"]
    M -->|Next frame| F
    H --> O
    O -->|RGB24 pipe| I["ffplay preview"]
    O --> S["Optional RGB24 output file"]
```

The application launches FFmpeg and ffplay as separate child processes using POSIX `fork`, `exec` and pipes. Frames are transferred in packed `rgb24` format: three bytes per pixel. The input and output helpers handle partial pipe reads and writes.

With `--no-display`, ffplay is not launched. Frames can still be saved using `--output-rgb`.

## How it works

### 1. HSV chroma-key detection

Each live RGB pixel is converted to HSV. The shortest circular hue distance from the target hue is calculated:

```math
d_h = \min(|h-h_k|, 360-|h-h_k|)
```

The hue match uses a smoothstep transition between the configured tolerance and tolerance plus softness. A second smoothstep filters pixels by saturation. Its threshold is relaxed for darker pixels using their HSV value:

```math
s_{floor}=s_{min}(0.55+0.45\sqrt{v})
```

The two match scores are multiplied. Foreground opacity is the complement of the resulting key strength: `alpha = 1 - keyStrength`.

### 2. Temporal smoothing and feathering

The current raw foreground alpha is blended with the previous frame's temporally smoothed (unblurred) alpha:

```math
\alpha_t^{smooth} = w\alpha_{t-1}^{smooth} + (1-w)\alpha_t^{raw}
```

Here, `w` is controlled by `--temporal`. A separable horizontal/vertical box blur then refines the mask using sliding sums and clamped image boundaries. The unblurred temporal mask is retained for the next frame, preventing repeated spatial blur from widening stationary edges over time. The vertical pass processes 128-column tiles for improved memory locality.

### 3. Despill and compositing

The dominant channel of the selected key color determines which foreground channel is adjusted. For partially keyed pixels, only excess intensity in the dominant key channel is reduced toward the maximum of the other two channels; the despill operation never increases that channel. Fully opaque foreground pixels are preserved by the despill stage.

The final per-channel output is:

```math
C_{out}=\alpha C_{foreground}^{despill}+(1-\alpha)C_{background}
```

- `alpha = 1`: preserve the foreground.
- `alpha = 0`: use the stored background.
- Intermediate alpha: blend both images.

The result is clamped and rounded to 8-bit RGB. Blending operates directly on normalized RGB values, not linear-light color values.

### 4. CPU parallelism

OpenMP `parallel for` loops with static scheduling parallelize background capture, HSV/mask generation, horizontal blur, vertical blur and the final compositing pass. The program processes frames sequentially, with per-pixel and per-row/column parallelism inside individual frames.

The sliding-window blur and fixed number of per-pixel passes give linear time and memory complexity in the number of pixels for the supported blur radii.

## Performance and tuning

Start with 640×480 or 1280×720. The requested camera FPS is not a measured processing throughput guarantee.

```sh
OMP_NUM_THREADS=4 ./build/invisible_cloth \
    --camera /dev/video0 --width 640 --height 480 --fps 30
```

| Symptom | Adjustment |
| --- | --- |
| Cloth remains visible | Increase `--hue` gradually or improve lighting |
| Unrelated objects disappear | Reduce `--hue` or select a more distinctive key hue |
| Hard or jagged boundaries | Increase `--soft` or `--feather` |
| Mask flicker | Increase `--temporal` gradually |
| Trails during movement | Reduce `--temporal` |
| Colored edges | Adjust `--despill` and lighting |
| Slow processing | Lower resolution, reduce feathering or tune OpenMP thread count |

When a clean plate is active, the program prints mean compositor milliseconds per frame and processing FPS at shutdown. These numbers include mask generation, filtering and compositing, but exclude capture, file I/O, preview and background capture. They are not end-to-end live-camera FPS. No physical webcam benchmark has been performed.

To build without OpenMP:

```sh
cmake -S . -B build-serial -DCMAKE_BUILD_TYPE=Release -DINVISIBLE_CLOTH_OPENMP=OFF
cmake --build build-serial -j
```

## Testing

### Headless smoke test

Run without a webcam or graphical display:

```sh
OMP_NUM_THREADS=4 ./build/invisible_cloth \
    --camera 'lavfi:testsrc2=size=320x240:rate=30' \
    --width 320 --height 240 --fps 30 \
    --first-frame-background --no-display --frames 10
```

The synthetic source dimensions must match `--width` and `--height`; match its rate to `--fps` as well. Unlike the V4L2 input branch, the lavfi branch takes its source dimensions and rate from the filter expression itself.

Expected final line for an OpenMP build with four threads:

```text
Stopped after 10 frames. OpenMP threads: 4.
```

> [!NOTE]
> The automatic first-frame option activates the compositor even without a terminal. `testsrc2` is a smoke-test pattern, not a clean-plate demonstration; use the generated demo below for a controlled visual and pixel-level test.

### Automated regression tests

With Python 3 available at CMake configuration time, CTest registers a dependency-free integration test:

```sh
ctest --test-dir build --output-on-failure
```

The test checks exact keyed/non-keyed pixels, feather radii 1, 3 and 8 against an independent reference, the partial column tile, repeated-frame stability with temporal filtering disabled, malformed options and truncated raw input.

### Regenerate the demo

Python 3 and Pillow are only required for generating the demonstration assets, not for the C++ application. Install Pillow in a virtual environment or via your distribution package manager.

```sh
# Arch Linux
sudo pacman -S --needed python python-pillow
python tools/demo.py --binary build/invisible_cloth
```

The script draws a fixed synthetic room and a moving green fabric panel, writes raw input frames, runs the actual C++ compositor, and packages its output side by side with the input. It also checks exact output pixels with feathering and temporal smoothing disabled. The displayed demo uses feather radius 1 and temporal weight 0.12. All 64 input frames are processed; the animation shows the 63 moving-panel frames.

### Offline recording and export

The raw input/output format is RGB24: packed 8-bit RGB pixels with no header, timestamps or audio. Supply the correct dimensions and frame rate. The output path is overwritten if it exists. To use a recorded video whose first frame shows the empty background:

```sh
ffmpeg -i input.mp4 -vf 'scale=640:480,fps=30' -f rawvideo -pix_fmt rgb24 input.rgb

./build/invisible_cloth --input-rgb input.rgb --width 640 --height 480 --fps 30 \
    --first-frame-background --no-display --output-rgb output.rgb

ffmpeg -f rawvideo -pixel_format rgb24 -video_size 640x480 -framerate 30 \
    -i output.rgb -c:v libx264 -pix_fmt yuv420p output.mp4
```

Raw files can be large: 640×480 RGB24 at 30 FPS requires about 27.6 MB per second. The example uses FFmpeg's H.264 encoder, which must be available in your installation.

## Project structure

```text
.
├── .gitignore
├── CMakeLists.txt
├── README.md
├── docs/
│   ├── demo.gif        # Actual C++ output, animated comparison
│   └── demo.png        # Still comparison
├── src/
│   └── main.cpp        # Capture, processing, display and CLI
├── tests/
│   └── test_compositor.py
└── tools/
    └── demo.py         # Reproducible synthetic demonstration
```

Generated build directories and raw recordings should not be committed.

## Troubleshooting

**Camera not found or stream ends:** Check device permissions, supported modes and whether another application is using the camera.

```sh
v4l2-ctl --list-devices
v4l2-ctl --device=/dev/video0 --list-formats-ext
```

**Preview fails to open:** Verify that FFmpeg and ffplay are installed and on `PATH`. Try the headless smoke test to isolate capture problems.

```sh
command -v ffmpeg
command -v ffplay
```

**Keys do not work:** Focus the terminal from which the program was launched. A controlling terminal must be available.

**Effect is misaligned:** Return the scene to its empty state, fix the camera position, and press `b` to recapture the background.

**Build cache points to a different machine:** Use a fresh build directory (for example `cmake -S . -B build-local -DCMAKE_BUILD_TYPE=Release`). CMake caches are machine-specific.

## Limitations

- The effect uses color matching, not semantic person or clothing segmentation. Objects of similar hue can also disappear.
- Although the target accepts RGB hex values, detection primarily uses hue and saturation; neutral colors such as white, black and gray are not reliably distinguishable as key colors.
- A fixed camera and stationary clean background are required; the system does not reconstruct moving or unseen background content.
- Shadows, folds, reflections, exposure changes and motion blur may affect the mask.
- Temporal smoothing introduces a trade-off between flicker and motion trails.
- Processing and preview are connected by blocking pipes; the application does not implement a separate asynchronous frame queue.
- Raw RGB output is supported; compressed video export requires a separate FFmpeg command.
- The current implementation is Linux-oriented and relies on FFmpeg executables and POSIX APIs.

---

Built with C++20, FFmpeg, CMake and optional OpenMP.
