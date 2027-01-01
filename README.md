# Peanut Studio

[English](/README.md) | [中文](/docs/README_zh-CN.md) | [Français](/docs/README_fr-FR.md)

[![License: MIT](https://img.shields.io/badge/License-MIT-green)](/LICENSE)

[![Release](https://img.shields.io/github/v/release/Cle2ment/PeanutStudio?label=Release&color=blue)](https://github.com/Cle2ment/PeanutStudio/releases)
[![Build](https://github.com/Cle2ment/PeanutStudio/actions/workflows/build.yml/badge.svg)](https://github.com/Cle2ment/PeanutStudio/actions/workflows/build.yml)

[![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C?logo=c%2B%2B&logoColor=white)](https://en.cppreference.com/w/)
[![CUDA](https://img.shields.io/badge/GPU-CUDA-76B900?logo=nvidia&logoColor=white)](https://developer.nvidia.com/cuda-toolkit)
[![Zig](https://img.shields.io/badge/CPU_SIMD-Zig-F7A41D?logo=zig&logoColor=white)](https://ziglang.org/)
[![Python](https://img.shields.io/badge/Test-Python_3-3776AB?logo=python&logoColor=white)](https://python.org/)

[![uv](https://img.shields.io/badge/Package-uv-7248B9?logo=uv&logoColor=white)](https://docs.astral.sh/uv/)
[![Xmake](https://img.shields.io/badge/Build-Xmake-brightgreen)](https://xmake.io/)

[![DeepSeek](https://img.shields.io/badge/Translate-DeepSeek-5786FE?logo=deepseek)](https://deepseek.com/)

Peanut Studio is a Windows editor and path tracer for NVIDIA RTX. Import a textured Blender export, light it with an HDR environment, edit instances and save a portable project. The editor and `peanut.exe` render the same scene with the same OptiX integrator.

![A textured camera rendered in Peanut Studio](/screenshots/studio-camera.png)

## Open a scene

Download `PeanutStudio-camera-example.zip` from [Releases](https://github.com/Cle2ment/PeanutStudio/releases). It contains two editable projects, not the application. Extract it with both `assets-*` folders intact. Drop `camera-wide.peanut` or `camera-pair.peanut` into Studio to open the corresponding view.

If the release includes a `PeanutStudio-*-win64.zip` application archive, extract it in full and launch `peanut-editor.exe`. Otherwise, follow the build instructions below. Keep the asset compiler, `Probe.ptx`, DLLs and licenses together. You need Windows x64, NVIDIA RTX, a driver compatible with CUDA 13.5 and OptiX 9.1, and the Vulkan runtime. Running the package does not require the build tools.

1. Drop a static `.glb` or `.gltf` into the window. Keep external buffers and textures in their original folders relative to the model. For neutral studio lighting and softbox reflections, drop [Studio Small 09](/examples/lighting/studio_small_09_1k.hdr) with the model or select **HDR** (**Open HDR** in narrow windows). Without an HDR file, a new session starts with uniform neutral lighting.
2. Right-drag to orbit in **Auto frame** and scroll to zoom. Click the model, then choose **Inspector → Object → Duplicate instance**. Select a material slot on the copy and change its base color. The original keeps its material.
3. Set the output resolution under **Inspector → Scene → Output**. Choose a preset or enter both dimensions and press **Apply size**. The **Preview** readout shows the pixels rendered in the viewport, not the saved output size. For example, a 3840×2160 project previews at 1280×720 when idle and 640×360 while orbiting.
4. Wait for the preview to settle and press `Ctrl+S`. Save as `camera.peanut` in a new folder. To move the project, copy that folder, including **all** its `assets-*` directories. Reopen the `.peanut` file on its own.

![Two instances with different base colors, rendered at 256 samples per pixel](/screenshots/studio-pair.png)

## Render a saved project

Run from the extracted directory or `build/windows/x64/release`. Use a new output name for each render. The first command uses the saved output resolution, camera and sampling settings. The second overrides resolution and sampling for this render only.

```powershell
.\peanut.exe render "C:\Scenes\camera.peanut" --output camera.exr --preview camera.png
.\peanut.exe render "C:\Scenes\camera.peanut" --width 1280 --height 960 --samples 256 --aovs --output final.exr --preview final.png
```

EXR stores linear RGB before exposure and denoising. PNG applies exposure, Reinhard tone mapping and sRGB encoding. A project supplies its own environment. For a `.rayscene` snapshot, pass `--environment` and a path to an HDR file. Neither RTX program falls back to the CPU sphere demo.

## Build from source

Install [Xmake](https://xmake.io/) 3.1.3 or later, MSVC Build Tools with C++23 support, the Windows SDK and Rust stable via rustup. The asset compiler is a separate CPU tool built with Cargo and its lockfile. The editor and sphere demo share a [CPUI frontend](/src/ui/Cargo.toml) built with Rust stable. The compositor uses `glslc` from the Vulkan SDK.

The CI build uses CUDA Toolkit 13.5.0 (`CUDA_PATH`), [OptiX 9.1 headers](https://github.com/NVIDIA/optix-dev/tree/v9.1.0) (`OptiX_ROOT` points to the directory containing `include`) and [Vulkan SDK](https://vulkan.lunarg.com/) 1.4.370.0 (`VULKAN_SDK`). The GUI needs a Vulkan 1.3 driver with dynamic rendering and synchronization2.

The source release does not bundle drivers or developer SDKs. Obtain them from their vendors under their respective licenses.

Clone recursively as shown below. GitHub’s source archives omit the Peanut submodule.

```powershell
git clone --recursive https://github.com/Cle2ment/PeanutStudio.git
cd PeanutStudio
.\scripts\Setup.bat
xmake run
```

`Setup.bat` initializes missing submodules, requires CUDA and builds Studio and the CLI in Release mode. `xmake build` and `xmake run` default to `peanut-editor`. To rebuild just the CLI, use `xmake build peanut-cli`. Close running programs before rebuilding.

[Xmake](/xmake/options.lua) gets GLM, GLFW, stb and the Catch2 test framework from xrepo. No root `vendor/` directory is needed. Keep [Peanut](https://github.com/Cle2ment/Peanut) at the commit recorded by Studio.

After changing SDKs, run `xmake f -c -m release --rt_cuda=on -y` and rebuild. Xmake refreshes `compile_commands.json` for clangd.

## Tests and the sphere demo

To run the CPU tests without NVIDIA SDKs, select the targets explicitly. The project check also needs Rust and a fixture, as described in the [editor guide](/docs/editor.md). Xmake remembers the configuration.

```powershell
xmake f -m release --rt_cuda=off -y
xmake build peanut-spheres-check
xmake run peanut-spheres-check
xmake build peanut-workspace-check
xmake run peanut-workspace-check
xmake f -m release --rt_cuda=detect -y
```

Studio and the CLI decode HDR images in C++ by default. For planar RGBE scanlines, select `--rt_rgbe=zig` with Zig on `PATH` or `--rt_rgbe=asm` for the Windows x64 kernels built with `ml64`. The latter selects AVX-512F, AVX2 or scalar C++ at runtime. Switch back with `--rt_rgbe=cpp`. See [decoder checks and formatting](/docs/editor.md#hdr-解码器).

Build the [sphere demo](/screenshots/example-accumulate.png) in [examples/spheres](/examples/spheres) with `xmake build peanut-spheres`, then start it with `xmake run peanut-spheres`. Its Vulkan window supports right-drag, WASD and Q/E. Only this renderer can fall back from CUDA to the CPU.

The demo’s CPU renderer uses `--rt_sphere_simd=detect` by default. On Windows x64, Xmake includes the Zig kernel if it finds `zig.exe` on `PATH`. Choose `zig` to require the compiler or `cpp` to build only the parallel C++ path. The kernel runs only on CPUs with AVX2 and FMA; other CPUs use C++. This option is independent of `rt_rgbe`.

## Technical guides

- [Editor controls and RTX checks](/docs/editor.md) · [Project format and recovery](/docs/studio-project.md) · [CLI and EXR channels](/docs/rtx-diagnostics.md)
- [Supported glTF features](/tools/peanut-assets/README.md) · [Snapshot format](/docs/scene-packet.md) · [Lean models and differential tests](/verification/README.md)
- [Windows packaging and release checks](/docs/distribution.md) · [Third-party notices](/docs/third-party-notices.txt)

[MIT License](/LICENSE) · Copyright (c) 2026 Cle2ment
