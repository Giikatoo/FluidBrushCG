# FluidBrushCG

A term project exploring a resolution-independent fluid brush for a
procedural marble texture, implemented with C++ and Vulkan.

The application evaluates a deterministic procedural marble field after
GPU-side reverse-drift composition of finite Mixwell brush strokes. It
implements the paper's Kelvinlet-style kernel and adaptive-midpoint
`rdSegment` method; progressive sampling and the full evaluation pipeline
are not implemented yet.

## Project materials

- [Project instructions](AGENT.md)
- [Computer Graphics term project brief](<2110479 Computer Graphics — Term Project Template 2026 (1).pdf>)
- [Vulkan and Mixwell implementation notes](skeleton.md)

## Build and run

Requirements: CMake 3.24+, the Vulkan SDK 1.3+ (including `glslc`), a C++20
compiler, and Git (GLFW is fetched at configure time). CMake compiles the
GLSL shaders to SPIR-V during the build.

```powershell
cmake -S . -B out/build -DCMAKE_BUILD_TYPE=Debug
cmake --build out/build
.\out\build\FluidBrushCG.exe
```

Options include `--validation`, `--frames N`, `--resolution WxH`,
`--demo-segments N`, `--integrator midpoint|euler`,
`--profile FILE.csv --warmup N`, and `--capture FILE.ppm`. The default
integrator is adaptive midpoint; `euler` is a same-step-controller first-order
baseline. Profiling records GPU compute and fragment-stage timestamps, along
with device, canvas size, and segment count. Hold the left mouse button and
drag to draw; press `R` to reset and `Esc` to quit. Example:

```powershell
.\out\build\FluidBrushCG.exe --validation --frames 36 --resolution 256x144 `
  --demo-segments 16 --integrator midpoint --profile results.csv --warmup 6
```

The quality evaluator compares adaptive midpoint and Euler against a
smaller-step CPU reference using the same procedural field. Add `--capture` to
the app command and `--gpu-capture` to compare actual GPU output:

```powershell
.\out\build\FluidBrushCG.exe --frames 2 --resolution 64x36 `
  --demo-segments 8 --capture canvas.ppm
python tools\quality_evaluation.py --width 64 --height 36 --segments 8 `
  --gpu-capture canvas.ppm
```

Without `--gpu-capture`, the quality comparison is CPU-only. See
[current.md](current.md) for measured results and limitations, and
[skeleton.md](skeleton.md) for the equations and GPU pipeline details.

## Quality checks

Run the repository integrity tests with Python 3.12 or newer:

```powershell
python -m unittest discover --start-directory tests --verbose
```
