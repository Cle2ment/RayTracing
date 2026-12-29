# Peanut Studio

[English](/README.md) | [中文](/docs/README_zh-CN.md) | [Français](/docs/README_fr-FR.md)

[![License: MIT](https://img.shields.io/badge/License-MIT-green)](/LICENSE)

[![Release](https://img.shields.io/github/v/release/Cle2ment/RayTracing?label=Release&color=blue)](https://github.com/Cle2ment/RayTracing/releases)
[![Build](https://github.com/Cle2ment/RayTracing/actions/workflows/build.yml/badge.svg)](https://github.com/Cle2ment/RayTracing/actions/workflows/build.yml)

[![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C?logo=c%2B%2B&logoColor=white)](https://en.cppreference.com/w/)
[![CUDA](https://img.shields.io/badge/GPU-CUDA-76B900?logo=nvidia&logoColor=white)](https://developer.nvidia.com/cuda-toolkit)
[![ISPC](https://img.shields.io/badge/CPU_Accel-ISPC-0071C5?logo=intel&logoColor=white)](https://ispc.github.io/)
[![Python](https://img.shields.io/badge/Test-Python_3-3776AB?logo=python&logoColor=white)](https://python.org/)

[![uv](https://img.shields.io/badge/Package-uv-7248B9?logo=uv&logoColor=white)](https://docs.astral.sh/uv/)
[![Xmake](https://img.shields.io/badge/Build-Xmake-brightgreen)](https://xmake.io/)

[![DeepSeek](https://img.shields.io/badge/Translate-DeepSeek-5786FE?logo=deepseek)](https://deepseek.com/)

Peanut Studio 是面向 NVIDIA RTX 的 Windows 场景编辑器和路径追踪器。你可以导入从 Blender 导出的带贴图模型，用 HDR 环境照明，编辑实例并保存可迁移的工程。编辑器和 `peanut.exe` 用同一个 OptiX 积分器渲染场景。

![Peanut Studio 渲染的带贴图相机](/screenshots/studio-camera.png)

## 打开场景

在[发行页面](https://github.com/Cle2ment/RayTracing/releases)下载 `PeanutStudio-camera-example.zip`。这个压缩包包含两份可编辑工程，不含程序。完整解压并保留两个 `assets-*` 目录，再把 `camera-wide.peanut` 或 `camera-pair.peanut` 拖入 Studio 即可打开对应的视图。

若发行版附带 `PeanutStudio-*-win64.zip` 程序包，请完整解压并启动 `peanut-editor.exe`。如未提供程序包，请按下文说明从源码构建。不要单独移出资产编译器、`Probe.ptx`、DLL 或许可证。运行环境为 Windows x64、NVIDIA RTX、兼容 CUDA 13.5 和 OptiX 9.1 的驱动以及 Vulkan 运行时，无需安装构建工具。

1. 将静态 `.glb` 或 `.gltf` 拖入窗口，可同时拖入一个 `.hdr`。外部缓冲区和贴图要按原来的目录结构放在模型旁。新会话未指定 HDR 时使用中性环境光。
2. 在 **Auto frame** 下按住右键拖动以环绕观察，滚轮缩放。点选模型，再选 **Inspector → Object → Duplicate**。选中副本的材质槽并修改基色，原件的材质保持不变。
3. 等完整预览就绪后按 `Ctrl+S`，在新文件夹中保存为 `camera.peanut`。迁移时复制整个文件夹，包括**所有** `assets-*` 子目录。重开时只选 `.peanut` 文件。

![两个实例分别使用不同基色，每像素采样 256 次](/screenshots/studio-pair.png)

## 渲染已保存的工程

在解压目录或 `build/windows/x64/release` 下运行，每次使用新的输出文件名。第一条命令使用工程保存的相机和采样参数，第二条仅为这次渲染覆盖分辨率和采样数。

```powershell
.\peanut.exe render "C:\Scenes\camera.peanut" --output camera.exr --preview camera.png
.\peanut.exe render "C:\Scenes\camera.peanut" --width 1280 --height 960 --samples 256 --aovs --output final.exr --preview final.png
```

EXR 保存曝光和降噪前的线性 RGB。PNG 依次应用曝光、Reinhard 色调映射和 sRGB 编码。工程自带环境设置；渲染 `.rayscene` 快照时需用 `--environment` 指定 HDR 文件。两个 RTX 程序都不会回退到 CPU 球体示例。

## 从源码构建

安装 [Xmake](https://xmake.io/) 3.1.3 或更高版本、支持 C++23 的 MSVC Build Tools、Windows SDK，并通过 rustup 安装 Rust stable。资产编译器是独立的 CPU 工具，构建时由 Cargo 按锁文件解析依赖。

CI 使用 CUDA Toolkit 13.5.0（`CUDA_PATH`）、[OptiX 9.1 头文件](https://github.com/NVIDIA/optix-dev/tree/v9.1.0)（`OptiX_ROOT` 指向包含 `include` 的目录）和 [Vulkan SDK](https://vulkan.lunarg.com/) 1.4.370.0（`VULKAN_SDK`）。图形界面需要支持动态渲染和 synchronization2 的 Vulkan 1.3 驱动。

源码发行版不含驱动和开发 SDK。请从官方渠道获取，并遵守各自的许可条款。

请按下面的命令递归克隆仓库。GitHub 自动生成的源码压缩包不含 Peanut 和 Dear ImGui 子模块。

```powershell
git clone --recursive https://github.com/Cle2ment/RayTracing.git
cd RayTracing
.\scripts\Setup.bat
xmake run
```

`Setup.bat` 会初始化缺失的子模块，要求启用 CUDA，并构建 Release 版 Studio 和 CLI。`xmake build` 和 `xmake run` 的默认目标是 `peanut-editor`。只重建命令行工具时用 `xmake build peanut-cli`。重建前先退出正在运行的程序。

Xmake 通过 xrepo 获取 GLM、GLFW、stb 和 Catch2，并为 clangd 更新 `compile_commands.json`。更换 SDK 后先执行 `xmake f -c -m release --rt_cuda=on -y` 再构建。请使用主仓记录的 [Peanut](https://github.com/Cle2ment/Peanut) 提交，以及 Peanut 指定的 ImGui 版本。

## 测试与球体示例

没有 NVIDIA SDK 时可显式选择 CPU 测试目标。工程检查还需要 Rust 和测试样本，详见[编辑器指南](/docs/editor.md)。Xmake 会保留配置。

```powershell
xmake f -m release --rt_cuda=off -y
xmake build RayTracing_test
xmake run RayTracing_test
xmake build peanut-workspace-check
xmake run peanut-workspace-check
xmake f -m release --rt_cuda=detect -y
```

原[球体示例](/screenshots/example-accumulate.png)仍可通过 `xmake build RayTracing` 和 `xmake run RayTracing` 构建并启动。其 Vulkan 窗口支持右键拖动、WASD 和 Q/E。只有这个渲染器能从 CUDA 回退到 CPU。构建时存在 `vendor/ispc/bin/ispc.exe` 且运行环境支持 AVX2 时，CPU 路径使用 ISPC，否则使用并行 C++。如需安装可选编译器，请在配置前运行 `.\scripts\Install-ISPC.ps1`。

## 技术文档

- [编辑器操作与 RTX 检查](/docs/editor.md) · [工程格式与恢复](/docs/studio-project.md) · [CLI 与 EXR 通道](/docs/rtx-diagnostics.md)
- [glTF 支持范围](/tools/peanut-assets/README.md) · [快照格式](/docs/scene-packet.md) · [Lean 模型与差分测试](/verification/README.md)
- [打包与发行检查](/docs/distribution.md) · [第三方声明](/docs/third-party-notices.txt)

[MIT 许可证](/LICENSE) · Copyright (c) 2026 Cle2ment
