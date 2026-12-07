# AI-use Log

This file discloses how AI assistance was used in FluidBrushCG, as required by
the 2110479 term-project brief. The project owner is responsible for every
claim and every line of code in this repository.

## Tool

GitHub Copilot (an AI assistant running in VS Code), used interactively through
chat across the project's sessions. No other generative AI service was used for
code or text unless listed here.

## What AI assisted with

| Area | AI contribution | Human responsibility |
| --- | --- | --- |
| Vulkan application (`src/`) | Drafted window, swapchain, compute/graphics setup, command recording, resize handling, presentation-mode option | Choosing scope, building, running with validation, reviewing |
| Shaders (`shaders/`) | Drafted the marble field, image sampling, and reverse-drift stroke composition | Checking the equations against the Mixwell paper and the CPU reference |
| Quality tool (`tools/`) | Drafted the CPU reference evaluator, PSNR and global SSIM computation | Deciding the metrics and affected-region rules |
| Tests (`tests/`) | Drafted the GPU regression test and Python tests | Running them on the target machine |
| Documentation (`README.md`, `docs/`, report, video script) | Drafted and edited text, the calculation walkthrough, and the rubric checklist | Verifying every number against `evaluation/` data |
| Experiments (`evaluation/`) | Helped script runs, collect CSV/log output, and summarize them | Running on the hardware, deciding what was kept or rejected |

## Requests by the project owner that shaped the work

- Dynamic Mixwell-style stroke history and a closer match to Mixwell's equations.
- Importing an arbitrary image as the starting canvas before launch.
- Brush-size step of 0.05 instead of 0.01.
- Removing features that went beyond the project's scope.
- Profiling, quality evaluation, report, and video script for the rubric.

## Cases where AI output was wrong or had to be corrected

- A synchronization-validation probe first expected a different diagnostic
  spelling from the one the installed validation layer emits; the observed
  `WRITE_AFTER_WRITE` message was then checked explicitly, together with a clean
  regression run and an unconfigured control.
- Four shader optimization attempts were measured and rejected as inconclusive
  instead of being reported as speedups.
- The README's description of the report contained an obsolete placeholder
  sentence, and its links broke after the docs were moved into `docs/`; both
  were corrected during repository cleanup.
- Earlier text overstated what the measurements show; wording was narrowed to
  the specific hardware, drivers, and test cases measured.

## Verification practice

- Vulkan validation layers were enabled for the recorded runs; see
  `evaluation/2026-12-06/` for logs.
- GPU output is compared with the CPU reference; see the quality JSON files.
- Timing figures come from GPU timestamps recorded in the CSV files.
- Figures in the manual, report, and video script must match those files.

## Licensing and ethics

- No datasets or third-party artwork are bundled; the default image is
  procedurally generated, and users supply their own images.
- Dependencies: GLFW (zlib/libpng license) and stb_image (MIT or public domain),
  fetched by CMake; the Vulkan SDK is installed separately.
- The method is inspired by the Mixwell paper (SIGGRAPH 2026); the project
  implements a subset and does not claim to reproduce the full system.
- Use only images you have the right to use with this tool.

Update this log whenever AI is used for a significant change.
