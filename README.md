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
`--demo-segments N`, `--integrator midpoint|euler`, and
`--profile FILE.csv --warmup N`. The default integrator is adaptive midpoint;
`euler` is a same-step-controller first-order baseline. Profiling records GPU
compute and fragment-stage timestamps, along with device, canvas size, and
segment count. Hold the left mouse button and drag to draw; press `R` to reset
and `Esc` to quit. Example:

```powershell
.\out\build\FluidBrushCG.exe --validation --frames 36 --resolution 256x144 `
  --demo-segments 16 --integrator midpoint --profile results.csv --warmup 6
```

The CPU quality proxy compares adaptive midpoint and Euler output against a
smaller-step CPU reference using the same procedural field:

```powershell
python tools\quality_evaluation.py --width 64 --height 36 --segments 8
```

It is a numerical proxy, not a readback or quality measurement of the GPU
framebuffer. See [current.md](current.md) for measured results and limitations,
and [skeleton.md](skeleton.md) for the equations and GPU pipeline details.

## Quality checks

Run the repository integrity tests with Python 3.12 or newer:

```powershell
python -m unittest discover --start-directory tests --verbose
```
