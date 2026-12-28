# Ray Tracing: Accelerated RT Demo

[English](/README.md) | [中文](/docs/README_zh-CN.md) | [Français](/docs/README_fr-FR.md)

[![License: MIT](https://img.shields.io/badge/License-MIT-green)](LICENSE)

[![Release](https://img.shields.io/github/v/release/Cle2ment/RayTracing?label=Release&color=blue)](https://github.com/Cle2ment/RayTracing/releases)
[![Build](https://github.com/Cle2ment/RayTracing/actions/workflows/build.yml/badge.svg)](https://github.com/Cle2ment/RayTracing/actions/workflows/build.yml)

[![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C?logo=c%2B%2B&logoColor=white)](https://en.cppreference.com/w/)
[![CUDA](https://img.shields.io/badge/GPU-CUDA-76B900?logo=nvidia&logoColor=white)](https://developer.nvidia.com/cuda-toolkit)
[![ISPC](https://img.shields.io/badge/CPU_Accel-ISPC-0071C5?logo=intel&logoColor=white)](https://ispc.github.io/)
[![Python](https://img.shields.io/badge/Test-Python_3-3776AB?logo=python&logoColor=white)](https://python.org/)

[![uv](https://img.shields.io/badge/Package-uv-7248B9?logo=uv&logoColor=white)](https://docs.astral.sh/uv/)
[![Xmake](https://img.shields.io/badge/Build-Xmake-brightgreen)](https://xmake.io/)

[![DeepSeek](https://img.shields.io/badge/Translate-DeepSeek-5786FE?logo=deepseek)](https://deepseek.com/)

## Overview

[Peanut Studio](docs/editor.md) is the Windows RTX editor for glTF, GLB and `.rayscene` files. With CUDA, OptiX 9.1, Vulkan, Rust stable and the submodules installed, run `xmake build peanut-editor` and `xmake run peanut-editor`. Right-drag to orbit in Auto frame. The editor can denoise the preview and share it with Vulkan. Edits stay in memory until you replace the scene or exit. For offline rendering, see the [RTX CLI](docs/rtx-diagnostics.md).

The default `RayTracing` target and the CPU fallbacks below apply to the sphere demo.

A real-time interactive path tracer built with C++23 on the [Peanut](https://github.com/Cle2ment/Peanut) application framework. **GPU-accelerated via NVIDIA CUDA** and **CPU-accelerated via Intel ISPC** — the entire path tracing pipeline runs on the GPU when CUDA is available, with CPU SIMD fallback via ISPC (AVX2).

### Rendering Backends

| Backend | Acceleration | When Used |
|---------|-------------|-----------|
| **CUDA GPU** | NVIDIA GPU (SM 7.5+) | Detected CUDA Toolkit |
| **ISPC CPU** | AVX2 SIMD | `vendor/ispc/bin/ispc.exe` detected |
| **C++ CPU** | `std::execution::par` multi-threaded | Fallback |

### Architecture

| Component | CPU | GPU (CUDA) |
|-----------|-----|------------|
| Ray Generation | ISPC `foreach` or `std::execution::par` | CUDA kernel — one thread per pixel |
| Ray-Sphere Intersection | Brute-force loop | `__device__` function |
| Path Tracing (5 bounces) | GGX Microfacet BRDF | GGX Microfacet BRDF |
| Random Number Generation | PCG Hash | PCG Hash (`__device__`) |
| Russian Roulette | After 3 bounces | After 3 bounces |
| Display | Peanut::Image (Vulkan) | Vulkan–CUDA external memory and semaphores, with D2H fallback |

**GPU Kernel Layout**: 16×16 thread blocks, one CUDA thread per pixel.

## Quick Start

Windows x64: install [Xmake](https://xmake.io/) 3.1.3 or newer, MSVC Build Tools with C++23 support and the Windows SDK. The interactive renderer also needs the [Vulkan SDK](https://vulkan.lunarg.com/) (`VULKAN_SDK`) and a Vulkan 1.3 driver with dynamic rendering and synchronization2. The CI SDK is 1.4.370.0; a 1.4 driver is not required.

```powershell
git clone --recursive https://github.com/Cle2ment/RayTracing.git
cd RayTracing
.\scripts\Setup.bat
xmake run RayTracing
```

## Build & Run

Run the commands below from the repository root. `scripts\Setup.bat` initializes missing submodules, sets up optional ISPC acceleration and builds Release. Close the app before rebuilding.

Xmake installs GLM 1.0.3, GLFW 3.4, stb 2026.03.18 and Catch2 3.11.0 from xrepo. Update shared package versions in both `xmake.lua` and `Peanut/xmake.lua`; only the test target links Catch2.

```powershell
xmake f -m debug -y
xmake build RayTracing
xmake run RayTracing
```

### Syncing the Peanut fork

Peanut follows `Cle2ment/Peanut` on `master`. Fresh recursive clones and CI use the commit recorded by RayTracing. Local builds use the current Peanut working tree without pulling or switching branches.

To update a clean checkout, run these commands from the RayTracing root. If you have local work in Peanut or ImGui, finish it first.

```powershell
git -C Peanut switch master
git -C Peanut pull --ff-only origin master
git -C Peanut submodule update --init --recursive
.\scripts\Setup.bat
```

ImGui stays at the revision selected by Peanut. After verifying the build, stage the new revision with `git add Peanut`. If you also changed Peanut, publish its commit before sharing the RayTracing update.

### Acceleration and editor support

Xmake remembers options. `--rt_cuda=detect` (default) checks the configured SDK, `CUDA_PATH` or `nvcc.exe` on PATH. `--rt_cuda=on` requires CUDA; use `--cuda="C:\path\to\toolkit"` to select a specific installation. NVCC compiles the device code as C++20. Choose a toolkit supporting the configured architectures, including `sm_120`.

```powershell
# CPU-only
xmake f -m release --rt_cuda=off -y
xmake build RayTracing

# Restore auto-detection
xmake f -m release --rt_cuda=detect -y
xmake build RayTracing
```

OptiX is optional (`OptiX_ROOT`, `OPTIX_PATH` or the default ProgramData installation). Setup and CI use `scripts/Install-ISPC.ps1` to download ISPC 1.30.0 and verify the archive with SHA-256. Setup preserves any existing `vendor/ispc/bin/ispc.exe`. Direct Xmake builds do not download ISPC: without it, the CPU backend uses parallel C++. Generated headers and objects live under `build/`.

Build `RayTracing` once before opening the folder in Winc or another clangd client. Xmake refreshes the root `compile_commands.json` on build when inputs change. Keep `.clangd` in Git, not the generated database. After an SDK change, run `xmake f -c -m release -y` and rebuild.

## File Structure

```
RayTracing/
├── RayTracing/src/             # Application source
│   ├── PeanutApp.cpp           # Entry point, ImGui UI, scene setup
│   ├── Renderer.h/cpp          # Renderer (CPU/GPU/ISPC dispatch)
│   ├── Camera.h/cpp            # FPS camera, ray direction pre-computation
│   ├── Ray.h                   # Ray struct
│   ├── Scene.h                 # Material, Sphere, Scene data
│   ├── PathTracer.ispc         # ISPC SIMD path tracing kernel
│   ├── CUDATypes.cuh           # GPU data structures
│   ├── CUDARenderer.cuh        # GPU kernels + device functions
│   ├── CUDARenderer.cu         # CUDA host wrappers (C linkage)
│   ├── CUDARenderer.h          # Host C++ interface + packing helpers
│   ├── VkCUDAInterop.h/cpp     # Vulkan-CUDA zero-copy memory sharing
│   └── OptiXDenoiser.h/cpp     # OptiX AI denoiser integration
├── xmake.lua                   # Build config (CUDA + ISPC + OptiX detection)
├── scripts/
│   ├── Setup.bat               # Release build
│   ├── Install-ISPC.ps1        # Optional SIMD compiler setup (local + CI)
│   └── golden/                  # Python Golden Image Test (uv managed)
│       ├── pyproject.toml
│       ├── test_golden.py        # SSIM/MSE regression test
│       └── uv.lock
├── test/golden/                 # CPU reference images
├── RayTracing/tools/            # Headless renderer
│   └── GoldenRenderer.cpp       # CLI CPU path tracer for CI
├── Peanut/                     # Git submodule (independent fork, modifiable for general-purpose improvements)
│   ├── Peanut/src/             # Peanut framework
│   └── vendor/imgui/           # ImGui docking submodule
├── .clangd                    # clangd + compile_commands.json
└── .github/workflows/          # CI/CD (build, test, golden image, release)
```

## Key Bindings

| Key | Action |
|-----|--------|
| Right Mouse + Drag | Rotate camera |
| W/A/S/D | Move camera |
| Q/E | Move down/up |
| Render button | Trigger re-render |
| Accumulate | Toggle progressive rendering |
| Reset | Clear accumulation buffer |

## Testing

### Unit Tests
```bash
xmake build RayTracing_test && xmake run RayTracing_test
```

### Golden Image Regression
```bash
xmake build GoldenRenderer
cd scripts/golden
uv sync                    # Install deps (numpy, scikit-image, Pillow)
uv run python test_golden.py    # Compare against golden images
uv run python test_golden.py --generate  # Generate new golden images
```
CI runs golden-test in self-consistency mode: renders twice within the same run and compares SSIM.

## Demonstration

![Random Sampling](/screenshots/example-random.png)
![Accumulated](/screenshots/example-accumulate.png)

## Troubleshooting

| Symptom | Cause | Solution |
|---------|-------|----------|
| `Peanut\Peanut\src\...` not found | Submodule not initialized | `git submodule update --init --recursive` |
| Viewport is black | CUDA architecture mismatch | Check GPU supports `sm_XX` in `xmake.lua` |
| `no kernel image is available` | nvcc not targeting your GPU | Add matching `add_cugencodes("compute_XX", "sm_XX")` in `xmake.lua` |

## License

MIT License. See [LICENSE](LICENSE) for details.

## Copyright

Copyright (c) 2026 Cle2ment
