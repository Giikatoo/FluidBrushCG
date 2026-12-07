# Vulkan App and Mixwell Brush Notes

This document records the current implementation and the subset of
*Mixwell: Sharp 2D Fluid Brushes for Progressive Physics-Based Mixing* used
by the project. Paper equation numbers below refer to the local
[paper](mixwell-2026-paper.pdf); the supplemental solver and full paper pipeline are
not reproduced.

## What the Application Does

- Opens a resizable 1280x720 GLFW window and creates a Vulkan 1.3 device and
  swapchain.
- Evaluates a deterministic procedural marble field or samples an imported
  image in a compute shader.
- Records left-mouse strokes as finite line segments. `R` clears the stroke
  history, `[` and `]` adjust the size, `Esc` exits, and `--frames N` runs a
  bounded smoke test. Each segment stores its own brush radius.
  `--demo-segments N` injects a deterministic sinusoidal stroke.
- For each output pixel, composes the stroke RDFs in reverse order, then
  evaluates the source field once at the resulting source coordinate.
- Presents the compute result through a full-screen triangle.

The initial image need not be a particular marble design. Mixwell's mapping
works on a chosen source texture; procedural marble is this project's
application-specific source field. A high-contrast deterministic pattern is
also useful when visually checking displacement.

## Mixwell Equations Implemented

The paper writes its two-dimensional Kelvinlet-style brush as

`K_e(r) = A_e(|r|) I + B_e(|r|) r r^T`, (26)

with

`r_e = sqrt(|r|^2 + e^2)`,
`A_e = 1 - |r| (|r|^2 + 2e^2) / r_e^3`,
`B_e = e^2 / (|r| r_e^3)`. (27)

For a brush-tip displacement `u`, the local field is `K_e(r) u`; the reverse
drift uses the negative direction (28). For finite strokes, the paper uses
body coordinates `r = p - x` and the body-frame kernel `K_B = K_e - I`
(equation 34). This avoids subtracting nearly equal world-space positions
near the brush tip.

For one segment from `a` to `b`, the implemented adaptive midpoint procedure
follows Algorithm 1:

1. Start at the end of the forward stroke: `x=b`, `r=p0-b`,
   `L=|a-b|`, `d=(a-b)/L`.
2. While distance `L` remains, choose
   `dL=min(L, alpha * max(e, |r|))` and `dx=dL*d`.
3. Evaluate `rMid = r + 0.5*K_B(r)*dx`,
   `dr = K_B(rMid)*dx`; update `r += dr`, `x += dx`, `L -= dL`.
4. Return the reverse drift `x+r-p0`.

The step-size scale is `alpha=0.1`, the paper's stated example setting.
When applying a stroke made of segments in chronological order, the shader
visits them from last to first and updates `p += RDF(p)`, following equation
32. Only after all segments have been composed does it evaluate the source
marble field or sample the imported image. This avoids resampling an already advected canvas after each
segment.

### Project-Specific Choices and Safeguards

- The canvas domain has shorter side 2; pixel coordinates are mapped with
  `2/min(width,height)` so the brush remains circular if the window is not
  square. The default brush radius is `e=0.07`, adjustable at startup with
  `--brush-radius` in the range 0.02 to 0.22. Each `[` or `]` press adjusts
  the radius by 0.05, clamped to that range.
- `--image FILE` decodes an image to RGBA8 and uploads it once to an sRGB
  sampled image. The compute shader samples it in linear space at the reverse
  mapped coordinate, fits it within the canvas, and composites alpha over white.
  The source survives canvas resize; resetting clears strokes, not the source.
- A maximum influence distance of `gamma*e` with `gamma=10` is used. Distant
  segments are skipped; a smooth fade in the final 10% of the radius avoids a
  hard discontinuity. This is a practical localization approximation, not an
  exact consequence of equations 26-34.
- The shader uses a 1024-iteration guard per segment. The analytic `B` term is
  evaluated with a small denominator floor at `|r|=0`; its `r r^T` product
  has a zero limiting contribution there. Long interactive mouse movements are
  split into segments so their minimum integration step fits within the guard.
- The stroke SSBO grows geometrically as needed. Its actual upper bound is the
  selected GPU's `maxStorageBufferRange` and available host/GPU memory, not a
  project-imposed segment count.
- `--integrator midpoint|euler` selects adaptive midpoint or a first-order
  adaptive Euler baseline using the same body-frame kernel and step controller.
- `--profile FILE.csv --warmup N` uses Vulkan timestamp queries to record
  compute and fragment-stage GPU times, per-frame active brush radius, and
  median and IQR summaries. The title bar also displays FPS and mean canvas
  compute time from completed GPU queries, refreshed roughly twice per second.
- `--capture FILE.ppm` reads back the final RGBA8 canvas for comparison with
  the independent CPU numerical reference.
- Two offscreen images alternate as compute output targets for frame
  synchronization. They are not fed back as the next frame's source texture;
  each pass recomputes from the source field and full stored RDF list, even
  when the input has not changed. Every pixel checks all stored segments;
  the influence cutoff skips integration, not the segment-distance check.

## Vulkan and Source Layout

| File | Responsibility |
| --- | --- |
| `src/main.cpp` | CLI options, exception reporting, application lifetime |
| `src/app/Window.*` | GLFW window, cursor/mouse input, Vulkan surface |
| `src/app/Application.*` | Frame loop, synchronization, swapchain recreation |
| `src/brush/BrushRenderer.*` | Images, descriptor sets, GPU stroke buffers, compute and display pipelines |
| `src/vulkan/VulkanContext.*` | Vulkan instance/device, validation, queue |
| `src/vulkan/Swapchain.*` | Swapchain and image views |
| `shaders/marble.comp` | Mixwell RDF integration plus source-field evaluation or image sampling |
| `shaders/fullscreen.*` | Present the computed canvas |
| `CMakeLists.txt` | C++20 build, GLFW and stb FetchContent, `glslc` SPIR-V compilation |

The following Windows build requires CMake 3.24+, Ninja, Vulkan SDK 1.3+ with
`glslc`, a configured C++20 compiler environment, and Git for GLFW and stb
FetchContent.

```powershell
cmake -S . -B out/build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build out/build
.\out\build\FluidBrushCG.exe --validation
```

## Scope

This application uses one finite-stroke brush, not the paper's complete
progressive rendering system, other brush families, or supplemental solvers.
An accessible calculation walkthrough, measured values and limitations are in
[manual.md](manual.md); detailed evidence is in
[results.md](evaluation/2026-12-06/results.md).
