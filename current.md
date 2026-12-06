# Current Project Status

Updated: 2026-12-06

## Status

The application renders procedural marble and applies interactive finite
Mixwell strokes on the GPU. It now has a repeatable Euler baseline, GPU
timestamp profiling, resolution/workload controls, GPU canvas capture, and
GPU-vs-CPU quality measurements. This is a useful evaluated subset, not a
complete reproduction of the paper or a finished course submission.

## Implemented

- Vulkan 1.3 application, resizable GLFW window, swapchain, dynamic rendering,
  synchronization2, and optional validation.
- Deterministic procedural marble is evaluated at the final backtraced source
  coordinate; brush operations do not repeatedly resample an intermediate
  canvas. The marble field uses trigonometric warping so independent CPU and
  GPU calculations remain comparable despite floating-point hash divergence.
- GPU Kelvinlet-style brush kernel from Mixwell equations 26-28 and body-frame
  `rdSegment` using `K_B = K - I`, adaptive midpoint integration, and reverse
  chronological composition. The integration step scale is `alpha = 0.1`;
  each segment is guarded at 1024 steps.
- A localized smoothstep mask uses `gamma = 10` brush radii to avoid evaluating
  distant segments. Its fade interval is a project-specific approximation.
- Interactive mouse strokes, `R` to reset, and `Esc` to exit. Stroke buffers
  grow geometrically up to the device's `maxStorageBufferRange` and available
  memory; there is no project-imposed stroke-count limit.
- `--resolution WxH` selects canvas dimensions independently from the window;
  `--demo-segments N` creates a deterministic sinusoidal test stroke.
- `--integrator midpoint|euler` selects Mixwell's midpoint integration or a
  first-order adaptive Euler baseline using the same body-frame kernel and
  step-size controller.
- `--profile FILE.csv --warmup N` uses Vulkan timestamps to record compute and
  fragment-stage GPU times, device metadata, per-frame resolution and segment
  count, then summarizes median and interquartile range (IQR).
- `--capture FILE.ppm` reads back the final RGBA8 GPU canvas for numerical
  comparison with the CPU reference.
- `tools/quality_evaluation.py` renders a deterministic CPU proxy for midpoint
  and Euler, compares both against a smaller-step midpoint reference, and can
  compare a captured GPU canvas to that same reference.

The initial texture is not specified by Mixwell; procedural marble is the
project brief's selected source field. “90% similarity” is not a measured
property, so no reproduction percentage is claimed.

## GPU Measurements

All rows used an NVIDIA GeForce RTX 4060 Laptop GPU, the Debug build, six
warm-up frames, and 30 measured frames. The validation layer was enabled for
all runs. Times are medians and IQRs from the application's GPU timestamp
queries; `compute` is the canvas pass, while `fragment` measures the
full-screen fragment stage, not total presentation latency.

| Integrator / ablation | Canvas | Segments | Compute median (ms) | Compute IQR (ms) | Fragment median (ms) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Adaptive midpoint | 256x144 | 16 | 0.036656 | 0.014216 | 0.009216 |
| Adaptive Euler baseline | 256x144 | 16 | 0.028192 | 0.014104 | 0.009216 |
| Midpoint, higher resolution | 512x288 | 16 | 0.070112 | 0.006496 | 0.009216 |
| Midpoint, more segments | 256x144 | 64 | 0.097088 | 0.010848 | 0.009216 |

The baseline differs only in using a first-order Euler update instead of the
midpoint update; both use the same ODE, epsilon, adaptive step controller,
stroke, localization mask, and GPU. These measurements show this device/build
and these workloads only; they are not cross-device performance claims.
The canvas pass became slower both when pixel count increased fourfold
(256x144 to 512x288) and when stroke length increased from 16 to 64 segments.

## Image Quality Evaluation

Command:

```powershell
python tools\quality_evaluation.py --width 64 --height 36 --segments 8
```

Settings: `epsilon=0.07`, tested `alpha=0.1`, and a same-kernel adaptive
midpoint reference at `alpha=0.025`. RGB errors compare CPU-rendered images
over the complete image domain. For an actual GPU comparison, capture a canvas
and add `--gpu-capture`:

```powershell
out\brush-milestone\FluidBrushCG.exe --validation --frames 2 `
  --resolution 64x36 --demo-segments 8 --capture out\brush-milestone\capture.ppm
python tools\quality_evaluation.py --width 64 --height 36 --segments 8 `
  --gpu-capture out\brush-milestone\capture.ppm
```

| Method | MSE | PSNR (dB) | Global SSIM |
| --- | ---: | ---: | ---: |
| Adaptive midpoint | 3.7837e-09 | 84.221 | 0.99999996 |
| Adaptive Euler baseline | 4.0180e-05 | 43.960 | 0.99959452 |

The reported SSIM is the global moment-based form implemented by the script,
not windowed SSIM. The CPU rows compare Python float64 calculations to the
smaller-step Python reference. A GPU canvas was captured at 64x36 with eight
segments and compared to that reference:

| Comparison | MSE | PSNR (dB) | Global SSIM |
| --- | ---: | ---: | ---: |
| Captured GPU canvas vs. CPU reference | 1.3423e-06 | 58.721 | 0.99998680 |
| Captured GPU canvas vs. CPU midpoint (`alpha=0.1`) | 1.3400e-06 | 58.729 | 0.99998683 |

This capture includes GPU float32 arithmetic and RGBA8 quantization. It is
still a small deterministic test, not a perceptual study or correctness proof
against Mixwell's source implementation.

## Verification Performed

- Built the application and GLSL shaders with Clang 23.1.4, CMake/Ninja,
  Vulkan SDK 1.4.363, and `glslc` in `out/brush-milestone`.
- Ran a Vulkan validation smoke test with `--frames 8 --resolution 256x144
  --demo-segments 129 --profile ... --warmup 2`; it exited successfully with
  validation enabled and no validation warnings/errors printed.
- Ran a validated 64x36 GPU capture with eight demo segments and compared its
  RGB output against the CPU reference; no validation warnings/errors printed.
- Ran the four GPU measurement cases above. Each completed successfully and
  wrote 30 measured frames to CSV.
- `python -m unittest discover --start-directory tests --verbose` passes all
  4 tests, including the CPU integrator comparison.
- `git diff --check` passes.

## Not Yet Implemented / Limitations

- Visual appearance and interactive strokes have not been independently
  reviewed; the numerical GPU check uses a small deterministic test case.
- Progressive Roberts R2 sampling/temporal accumulation, `rdLine`, affine
  brushes, and several paper examples are not implemented.
- The smooth localization mask changes the far field; the 1024-step guard can
  truncate unusually long integrations.
- The brush models the paper's quasi-static potential flow, not inertia,
  turbulence, or physical pigment transport.
- A course report, demo video, project page, and final research/AI-use
  attribution still need to be prepared.
- Build and runtime verification cover one Windows machine/GPU only.

`AGENT.md` requires that this status file be updated as implementation and
verification change.
