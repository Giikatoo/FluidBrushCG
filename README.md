# FluidBrushCG

A term project exploring a resolution-independent fluid brush for a
procedural marble texture or an imported image, implemented with C++ and Vulkan.

The application evaluates a procedural marble field or an imported image after
GPU-side reverse-drift composition of finite brush strokes. Its fluid-brush
method is inspired by the finite-stroke method in Mixwell; it is not intended
to reproduce the complete research system.

## Project materials

- [Thai user guide and calculation walkthrough](docs/manual.md)
- [Experiments and evidence](evaluation/2026-12-06/results.md)
- [Rubric and submission checklist](docs/rubric-3-5.md)
- [Technical report (PDF)](evaluation/2026-12-06/technical-report.pdf) and
  [LaTeX source](evaluation/2026-12-06/technical-report.tex)
- [Video script and recording guide](docs/video-script.txt)
- [Project instructions](AGENT.md)
- [AI-use log](AI_USE.md)
- [Computer Graphics term project brief](<docs/2110479 Computer Graphics — Term Project Template 2026 (1).pdf>)
- [Vulkan and Mixwell implementation notes](docs/skeleton.md)

## Build and run

The following Windows PowerShell example uses CMake 3.24+, Ninja, the Vulkan
SDK 1.3+ (including `glslc`), a C++20 compiler, and Git. CMake fetches GLFW and
stb at configure time and compiles the GLSL shaders to SPIR-V during the build.
For MSVC, run it from a Developer PowerShell with the compiler environment set.
Use a new build directory if an existing one uses a different generator.

```powershell
cmake -S . -B out/build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build out/build
.\out\build\FluidBrushCG.exe
```

Options include `--validation`, `--frames N`, `--resolution WxH`,
`--brush-radius N`, `--demo-segments N`, `--integrator midpoint|euler`,
`--profile FILE.csv --warmup N`, `--capture FILE.ppm`, `--image FILE`,
`--repeated-resampling`, and
`--no-vsync`. The latter requests immediate presentation for profiling and
fails if the surface does not support it; it may cause tearing. The default
remains FIFO (VSync). The default integrator is adaptive midpoint; `euler` is
a same-step-controller first-order baseline. Profiling records GPU compute and
fragment-stage timestamps, along
with device, canvas size, and segment count. Hold the left mouse button and
drag to draw; tap `[` or `]` to decrease or increase the brush radius, press
`R` to reset and `Esc` to quit. The window title shows the current brush
radius, FPS, and GPU compute time; GPU time is shown as `N/A` when the selected
queue does not support timestamps. FPS is presentation rate, while GPU time
is the canvas compute pass only, not GPU utilization or total frame time.

`--brush-radius` accepts values from 0.02 to 0.22 in canvas units (default
0.07); it selects the initial size. Each press of `[` or `]` changes it by
0.05, clamped to that range. Each new stroke segment keeps the radius
used when it was drawn, so changing the size does not alter earlier strokes.
The canvas uses two units along its shorter side. The output is scaled to fill
the window, which can stretch it if the canvas and window aspect ratios differ.

`--repeated-resampling` enables an experimental comparison mode. Each new
stroke segment deforms and bilinearly samples the previous RGBA8 canvas,
instead of composing all segments before sampling the original. No resampling
is performed on idle frames. Reset restores the source; resizing the canvas
replays the stored segments at the new size. The title marks this mode as
`[repeated]`. Its idle compute timing is not directly comparable to the
default mode, which recomputes every frame. This experiment does not model
other applications or establish that either mode is always faster or sharper.

To start with your own image instead of procedural marble:

```powershell
.\out\build\FluidBrushCG.exe --image "C:\Pictures\my image.png"
```

PNG, JPEG, BMP, TGA, GIF (first frame), PSD, HDR, PIC and binary PNM are
supported by stb_image, subject to its format restrictions. Image data is
converted to 8-bit RGBA and treated as sRGB; embedded color profiles and EXIF
orientation are not applied. The image is linearly sampled, fitted inside the
canvas without cropping or distortion, and centered on white; transparent
pixels are composited over white. Window scaling can still stretch the canvas.
`R` restores the imported image. Missing, invalid, or GPU-oversized images
produce an error instead of silently falling back to marble.

To save the final canvas, launch with `--capture canvas.ppm` and close the app
normally. The file is a binary PPM containing the raw linear RGB canvas, not
the window's sRGB-encoded display image.

```powershell
.\out\build\FluidBrushCG.exe --validation --frames 36 --resolution 256x144 `
  --demo-segments 16 --integrator midpoint --profile results.csv --warmup 6
```

The quality evaluator compares adaptive midpoint and Euler against a
smaller-step CPU reference using the same procedural field. It supports the
procedural source only, not imported images. Add `--capture` to the app
command and `--gpu-capture` to compare actual GPU output:

```powershell
.\out\build\FluidBrushCG.exe --frames 2 --resolution 64x36 `
  --demo-segments 8 --capture canvas.ppm
python tools\quality_evaluation.py --width 64 --height 36 --segments 8 `
  --gpu-capture canvas.ppm
```

The evaluator reports both whole-image and affected-region metrics when given
a capture. Use the same `--brush-radius` in both programs if it is changed.
Without `--gpu-capture`, the quality comparison is CPU-only. See
[manual.md](docs/manual.md) for a Thai user guide, measured results, and limitations,
[experiment results](evaluation/2026-12-06/results.md) for profiling and evaluation, and
[skeleton.md](docs/skeleton.md) for the equations and GPU pipeline details.

## Scope and credits

The default source field is generated by this project; users can supply artwork.
The finite brush follows the subset described in
[Mixwell's official project page](https://dougjam.github.io/mixwell-2026/).
GLFW is fetched by CMake and is distributed under its zlib/libpng license;
stb_image is fetched from stb and is available under the MIT license or public
domain. Vulkan and the SDK are supplied separately. AI assistance was used for code,
documentation, and debugging; the project owner must review the results.

The current compute pass recomputes the full canvas every frame, even when
the input has not changed; its work increases with canvas size and stroke
history. Four tested shader changes did not establish a reliable speedup.
The results include validation and quality comparisons for specific test
cases, not proof of correctness or performance for all inputs.

## Quality checks

Run the numerical and repository tests with Python 3.12 or newer:

```powershell
python -m unittest discover --start-directory tests --verbose
```

The GPU regression test requires a display and Vulkan validation layer. It
checks brush radius changes and imported image rendering, reset and resize:

```powershell
ctest --test-dir out/build --output-on-failure -R gpu_brush_radius
```
