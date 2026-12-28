# 光线追踪：加速 RT 演示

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

## 概述

[Peanut Studio](editor.md) 是 Windows RTX 场景编辑器，可打开 glTF、GLB 和 `.rayscene`。准备好 CUDA、OptiX 9.1、Vulkan、Rust stable 和子模块后，运行 `xmake build peanut-editor` 和 `xmake run peanut-editor`。在自动取景下右拖环绕，可切换显示降噪和 CUDA/Vulkan 互操作。编辑只保留在内存中，切换场景或退出后丢失。离线渲染见 [RTX 命令行](rtx-diagnostics.md)。

默认目标 `RayTracing` 和下文的 CPU 回退仅适用于球体示例。

一个基于 [Peanut](https://github.com/Cle2ment/Peanut) 应用框架、使用 C++23 构建的实时交互式路径追踪器。**通过 NVIDIA CUDA 实现 GPU 加速**，并**通过 Intel ISPC 实现 CPU 加速**——当 CUDA 可用时，整个路径追踪管线都在 GPU 上运行；否则通过 ISPC（AVX2）回退到 CPU SIMD。

### 渲染后端

| 后端 | 加速方式 | 使用时机 |
|---------|-------------|-----------|
| **CUDA GPU** | NVIDIA GPU（SM 7.5+） | 检测到 CUDA Toolkit |
| **ISPC CPU** | AVX2 SIMD | 检测到 `vendor/ispc/bin/ispc.exe` |
| **C++ CPU** | `std::execution::par` 多线程 | 回退方案 |

### 架构

| 组件 | CPU | GPU（CUDA） |
|-----------|-----|------------|
| 光线生成 | ISPC `foreach` 或 `std::execution::par` | CUDA 内核——每个像素一个线程 |
| 光线-球体求交 | 暴力循环 | `__device__` 函数 |
| 路径追踪（5 次反弹） | GGX 微表面 BRDF | GGX 微表面 BRDF |
| 随机数生成 | PCG Hash | PCG Hash（`__device__`） |
| 俄罗斯轮盘赌 | 3 次反弹后 | 3 次反弹后 |
| 显示 | Peanut::Image（Vulkan） | Vulkan–CUDA 外部内存与信号量，带 D2H 回退 |

**GPU 内核布局**：16×16 线程块，每个像素一个 CUDA 线程。

## 快速开始

Windows x64：安装 [Xmake](https://xmake.io/) 3.1.3 或更高版本、支持 C++23 的 MSVC Build Tools 以及 Windows SDK。交互式渲染器还需要 [Vulkan SDK](https://vulkan.lunarg.com/)（`VULKAN_SDK`）以及支持动态渲染和 synchronization2 的 Vulkan 1.3 驱动。CI 使用的 SDK 为 1.4.370.0；不要求 1.4 驱动。

```powershell
git clone --recursive https://github.com/Cle2ment/RayTracing.git
cd RayTracing
.\scripts\Setup.bat
xmake run RayTracing
```

## 构建与运行

在仓库根目录运行以下命令。`scripts\Setup.bat` 会初始化缺失的子模块、设置可选的 ISPC 加速并构建 Release。重新构建前请先关闭应用。

Xmake 会从 xrepo 安装 GLM 1.0.3、GLFW 3.4、stb 2026.03.18 和 Catch2 3.11.0。请在 `xmake.lua` 和 `Peanut/xmake.lua` 中同步更新共享包版本；只有测试目标链接 Catch2。

```powershell
xmake f -m debug -y
xmake build RayTracing
xmake run RayTracing
```

### 同步 Peanut fork

Peanut 在 `master` 分支上跟随 `Cle2ment/Peanut`。全新的递归克隆和 CI 使用 RayTracing 记录的提交。本地构建使用当前的 Peanut 工作树，不会拉取或切换分支。

要更新干净的检出，请在 RayTracing 根目录运行以下命令。如果你在 Peanut 或 ImGui 中有本地工作，请先完成它。

```powershell
git -C Peanut switch master
git -C Peanut pull --ff-only origin master
git -C Peanut submodule update --init --recursive
.\scripts\Setup.bat
```

ImGui 保持在 Peanut 选定的修订版本。验证构建后，使用 `git add Peanut` 暂存新修订版本。如果你也修改了 Peanut，请在分享 RayTracing 更新之前先发布其提交。

### 加速与编辑器支持

Xmake 会记住选项。`--rt_cuda=detect`（默认）会检查已配置的 SDK、`CUDA_PATH` 或 PATH 上的 `nvcc.exe`。`--rt_cuda=on` 要求 CUDA；使用 `--cuda="C:\path\to\toolkit"` 选择特定安装。NVCC 以 C++20 编译设备代码。请选择支持所配置架构（包括 `sm_120`）的工具包。

```powershell
# CPU-only
xmake f -m release --rt_cuda=off -y
xmake build RayTracing

# Restore auto-detection
xmake f -m release --rt_cuda=detect -y
xmake build RayTracing
```

OptiX 是可选的（`OptiX_ROOT`、`OPTIX_PATH` 或默认的 ProgramData 安装）。Setup 和 CI 使用 `scripts/Install-ISPC.ps1` 下载 ISPC 1.30.0，并使用 SHA-256 验证归档。Setup 会保留任何现有的 `vendor/ispc/bin/ispc.exe`。直接使用 Xmake 构建不会下载 ISPC：如果没有 ISPC，CPU 后端使用并行 C++。生成的标头和对象文件位于 `build/` 下。

在 Winc 或其他 clangd 客户端中打开文件夹之前，请先构建一次 `RayTracing`。当输入发生变化时，Xmake 会在构建时刷新根目录的 `compile_commands.json`。请将 `.clangd` 保留在 Git 中，而不是生成的数据库。更改 SDK 后，运行 `xmake f -c -m release -y` 并重新构建。

## 文件结构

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

## 按键绑定

| 按键 | 操作 |
|-----|--------|
| 鼠标右键 + 拖动 | 旋转相机 |
| W/A/S/D | 移动相机 |
| Q/E | 下移/上移 |
| Render 按钮 | 触发重新渲染 |
| Accumulate | 切换渐进式渲染 |
| Reset | 清空累积缓冲区 |

## 测试

### 单元测试
```bash
xmake build RayTracing_test && xmake run RayTracing_test
```

### 黄金图像回归
```bash
xmake build GoldenRenderer
cd scripts/golden
uv sync                    # Install deps (numpy, scikit-image, Pillow)
uv run python test_golden.py    # Compare against golden images
uv run python test_golden.py --generate  # Generate new golden images
```
CI 以自一致性模式运行黄金测试：在同一次运行中渲染两次并比较 SSIM。

## 演示

![随机采样](/screenshots/example-random.png)
![累积](/screenshots/example-accumulate.png)

## 故障排除

| 症状 | 原因 | 解决方案 |
|---------|-------|----------|
| 找不到 `Peanut\Peanut\src\...` | 子模块未初始化 | `git submodule update --init --recursive` |
| 视口为黑色 | CUDA 架构不匹配 | 检查 GPU 是否支持 `xmake.lua` 中的 `sm_XX` |
| `no kernel image is available` | nvcc 未针对你的 GPU | 在 `xmake.lua` 中添加匹配的 `add_cugencodes("compute_XX", "sm_XX")` |

## 许可证

MIT 许可证。详情请参阅 [LICENSE](LICENSE)。

## 版权

Copyright (c) 2026 Cle2ment
