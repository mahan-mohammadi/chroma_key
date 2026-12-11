# Invisible Cloth — Real-time C++20

A CPU-based real-time chroma-key compositor for Linux. It reads live frames from a V4L2 camera using the FFmpeg command-line program, performs color-key detection and compositing in C++, and displays the result through ffplay. The image-processing code does not use OpenCV or a GPU.

## Requirements (Arch Linux)

```sh
sudo pacman -S --needed cmake gcc ffmpeg
```

Your user must have permission to read the camera device. On Arch, this commonly means membership in the `video` group; log out and back in after changing group membership.

## Build

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

## Run

```sh
./build/invisible_cloth --camera /dev/video0 --width 1280 --height 720 --fps 30 --color '#00ff00'
```

If your webcam uses a different device or resolution, change those arguments. You can inspect camera modes with:

```sh
v4l2-ctl --list-devices
v4l2-ctl --device=/dev/video0 --list-formats-ext
```

Install `v4l-utils` if `v4l2-ctl` is not present.

## Controls

1. Start the program with the camera pointed at the scene.
2. Keep the scene empty and press **b** in the terminal to capture the clean background.
3. Enter the scene wearing the selected-color cloth. The matching pixels are replaced with the stored background.
4. Press **b** again to recapture the clean plate, **r** to clear it, or **q** to quit.

The display opens in a separate ffplay window. Do not move the camera after capturing the background. Lock camera exposure and white balance where possible. For a synthetic input smoke test without a webcam, use `--camera 'lavfi:testsrc2=size=320x240:rate=30' --width 320 --height 240 --no-display --frames 10`.

## Options

- `--camera PATH`: V4L2 device (default `/dev/video0`).
- `--width N`, `--height N`, `--fps N`: capture mode.
- `--color '#RRGGBB'`: target color; any RGB color is accepted.
- `--hue N`: hue tolerance in degrees.
- `--soft N`: soft hue transition width in degrees.
- `--min-sat N`: saturation threshold, 0..1.
- `--feather N`: mask blur radius in pixels, 0..8.
- `--despill N`: reduce key-color contamination at edges, 0..1.
- `--temporal N`: previous-frame mask contribution, 0..0.9. Higher values reduce flicker but can leave trails during fast motion.
- `--no-display`: process without starting ffplay (useful for testing).
- `--frames N`: stop after N frames (testing).

Example for blue cloth:

```sh
./build/invisible_cloth --camera /dev/video0 --color '#0066ff' --hue 15
```

## How it works

- HSV hue distance detects the selected cloth color; saturation rejects gray/white regions.
- The saturation threshold is relaxed for darker pixels to help with shaded cloth.
- A temporally smoothed alpha mask reduces frame-to-frame flicker.
- A separable box blur softens the mask boundary.
- Despill reduces key-color contamination near semi-transparent edges.
- The stored clean plate supplies the pixels behind the cloth.
- OpenMP parallelizes mask generation, blur passes, and compositing where available.

## Limitations

This is a clean-plate effect, not semantic clothing segmentation. Any object with a similar color can also become transparent. The background and camera must remain stationary; moving background objects will not be reconstructed correctly. Strong shadows, folds, motion blur, reflections, and color spill can require tuning. Temporal filtering trades flicker for a small amount of lag/ghosting. Real-time performance depends on camera resolution, CPU, and OpenMP thread count.

Try 640x480 or 1280x720 first. You can limit OpenMP threads, for example:

```sh
OMP_NUM_THREADS=4 ./build/invisible_cloth --camera /dev/video0 --width 1280 --height 720
```

This version targets Linux/V4L2 and expects `ffmpeg` and `ffplay` to be available in `PATH`.
