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

Peanut Studio 是一款面向 NVIDIA RTX 的 Windows 编辑器和路径追踪器。导入带纹理的 Blender 导出文件，用 HDR 环境为其照明，编辑实例并保存可移植的项目。编辑器和 `peanut.exe` 使用相同的 OptiX 积分器渲染同一场景。

![在 Peanut Studio 中渲染的带纹理相机](/screenshots/studio-camera.png)

## 打开场景

从 [Releases](https://github.com/Cle2ment/PeanutStudio/releases) 下载 `PeanutStudio-camera-example.zip`。其中包含两个可编辑项目，而非应用程序。解压时请保留两个 `assets-*` 文件夹。将 `camera-wide.peanut` 或 `camera-pair.peanut` 拖入 Studio 即可打开相应视图。

如果发布包中包含 `PeanutStudio-*-win64.zip` 应用程序压缩包，请完整解压并启动 `peanut-editor.exe`。否则，请按照下方的构建说明操作。请将资源编译器、`Probe.ptx`、DLL 和许可证文件放在一起。你需要 Windows x64、NVIDIA RTX、与 CUDA 13.5 和 OptiX 9.1 兼容的驱动程序，以及 Vulkan 运行时。运行该软件包不需要构建工具。

1. 将静态 `.glb` 或 `.gltf` 拖入窗口。请将外部缓冲区和纹理保留在相对于模型的原始文件夹中。如需中性影棚照明和柔光箱反射，请将 [Studio Small 09](/examples/lighting/studio_small_09_1k.hdr) 与模型一起拖入，或选择 **HDR**（窄窗口中为 **Open HDR**）。如果没有 HDR 文件，新会话将以均匀的中性照明启动。
2. 在 **Auto frame** 模式下按住右键拖动以环绕观察，滚动滚轮以缩放。点击模型，然后选择 **Inspector → Object → Duplicate instance**。在副本上选择一个材质槽并更改其基础颜色。原始对象保留其材质。
3. 在 **Inspector → Scene → Output** 下设置输出分辨率。选择一个预设，或输入两个维度后按 **Apply size**。**Preview** 读数显示的是视口中渲染的像素数，而非保存的输出尺寸。例如，3840×2160 的项目在空闲时以 1280×720 预览，环绕观察时以 640×360 预览。
4. 等待预览稳定后按 `Ctrl+S`。在新文件夹中保存为 `camera.peanut`。要移动项目，请复制该文件夹，包括其**所有** `assets-*` 目录。然后单独重新打开 `.peanut` 文件。

![两个具有不同基础颜色的实例，以每像素 256 个采样渲染](/screenshots/studio-pair.png)

## 渲染已保存的项目

从解压目录或 `build/windows/x64/release` 运行。每次渲染请使用新的输出名称。第一条命令使用保存的输出分辨率、相机和采样设置。第二条命令仅针对本次渲染覆盖分辨率和采样设置。

```powershell
.\peanut.exe render "C:\Scenes\camera.peanut" --output camera.exr --preview camera.png
.\peanut.exe render "C:\Scenes\camera.peanut" --width 1280 --height 960 --samples 256 --aovs --output final.exr --preview final.png
```

EXR 在曝光和降噪之前存储线性 RGB。PNG 会应用曝光、Reinhard 色调映射和 sRGB 编码。项目自带其环境。对于 `.rayscene` 快照，请传入 `--environment` 和 HDR 文件的路径。两个 RTX 程序都不会回退到 CPU 球体演示。

## 从源代码构建

安装 [Xmake](https://xmake.io/) 3.1.3 或更高版本、支持 C++23 的 MSVC Build Tools、Windows SDK，以及通过 rustup 安装的 Rust stable。资源编译器是一个使用 Cargo 及其锁文件构建的独立 CPU 工具。编辑器和球体演示共享一个使用 Rust stable 构建的 [CPUI 前端](/src/ui/Cargo.toml)。合成器使用 Vulkan SDK 中的 `glslc`。

CI 构建使用 CUDA Toolkit 13.5.0（`CUDA_PATH`）、[OptiX 9.1 头文件](https://github.com/NVIDIA/optix-dev/tree/v9.1.0)（`OptiX_ROOT` 指向包含 `include` 的目录）以及 [Vulkan SDK](https://vulkan.lunarg.com/) 1.4.370.0（`VULKAN_SDK`）。GUI 需要支持动态渲染和 synchronization2 的 Vulkan 1.3 驱动程序。

源代码发布包不包含驱动程序或开发者 SDK。请根据各自供应商的许可证从其处获取。

按下所示方式递归克隆。GitHub 的源代码归档不包含 Peanut 子模块。

```powershell
git clone --recursive https://github.com/Cle2ment/PeanutStudio.git
cd PeanutStudio
.\scripts\Setup.bat
xmake run
```

`Setup.bat` 会初始化缺失的子模块，要求安装 CUDA，并以 Release 模式构建 Studio 和 CLI。`xmake build` 和 `xmake run` 默认针对 `peanut-editor`。要仅重新构建 CLI，请使用 `xmake build peanut-cli`。重新构建前请关闭正在运行的程序。

[Xmake](/xmake/options.lua) 从 xrepo 获取 GLM、GLFW、stb 和 Catch2 测试框架。不需要根目录下的 `vendor/` 目录。请将 [Peanut](https://github.com/Cle2ment/Peanut) 保持在 Studio 记录的提交版本。

更改 SDK 后，运行 `xmake f -c -m release --rt_cuda=on -y` 并重新构建。Xmake 会为 clangd 刷新 `compile_commands.json`。

## 测试和球体演示

要在没有 NVIDIA SDK 的情况下运行 CPU 测试，请显式选择目标。项目检查还需要 Rust 和一个测试夹具，详见[编辑器指南](/docs/editor.md)。Xmake 会记住配置。

```powershell
xmake f -m release --rt_cuda=off -y
xmake build peanut-spheres-check
xmake run peanut-spheres-check
xmake build peanut-workspace-check
xmake run peanut-workspace-check
xmake f -m release --rt_cuda=detect -y
```

Studio 和 CLI 默认使用 C++ 解码 HDR 图像。对于平面 RGBE 扫描线，可在 `PATH` 中有 Zig 时选择 `--rt_rgbe=zig`，或选择 `--rt_rgbe=asm` 以使用由 `ml64` 构建的 Windows x64 内核。后者会在运行时选择 AVX-512F、AVX2 或标量 C++。使用 `--rt_rgbe=cpp` 可切换回来。参见[解码器检查和格式化](/docs/editor.md#hdr-解码器)。

使用 `xmake build peanut-spheres` 构建 [examples/spheres](/examples/spheres) 中的[球体演示](/screenshots/example-accumulate.png)，然后使用 `xmake run peanut-spheres` 启动它。其 Vulkan 窗口支持右键拖动、WASD 和 Q/E。只有此渲染器可以从 CUDA 回退到 CPU。

该演示的 CPU 渲染器默认使用 `--rt_sphere_simd=detect`。在 Windows x64 上，如果 Xmake 在 `PATH` 中找到 `zig.exe`，就会包含 Zig 内核。选择 `zig` 以要求使用该编译器，或选择 `cpp` 以仅构建并行 C++ 路径。该内核仅在具有 AVX2 和 FMA 的 CPU 上运行；其他 CPU 使用 C++。此选项独立于 `rt_rgbe`。

## 技术指南

- [编辑器控件和 RTX 检查](/docs/editor.md) · [项目格式和恢复](/docs/studio-project.md) · [CLI 和 EXR 通道](/docs/rtx-diagnostics.md)
- [支持的 glTF 功能](/tools/peanut-assets/README.md) · [快照格式](/docs/scene-packet.md) · [精简模型和差分测试](/verification/README.md)
- [Windows 打包和发布检查](/docs/distribution.md) · [第三方声明](/docs/third-party-notices.txt)

[MIT 许可证](/LICENSE) · 版权所有 (c) 2026 Cle2ment
