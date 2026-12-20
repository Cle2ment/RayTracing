# Ray Tracing: 加速 RT 演示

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

一款基于 [Peanut](https://github.com/Cle2ment/Peanut) 应用框架、使用 C++23 构建的实时交互式路径追踪器。**通过 NVIDIA CUDA 实现 GPU 加速**，**通过 Intel ISPC 实现 CPU 加速** —— 当 CUDA 可用时，整个路径追踪管线都在 GPU 上运行，并提供基于 ISPC（AVX2）的 CPU SIMD 回退方案。

### 渲染后端

| 后端 | 加速方式 | 使用时机 |
|---------|-------------|-----------|
| **CUDA GPU** | NVIDIA GPU (SM 7.5+) | 检测到 CUDA Toolkit |
| **ISPC CPU** | AVX2 SIMD | 检测到 `vendor/ispc/bin/ispc.exe` |
| **C++ CPU** | `std::execution::par` 多线程 | 回退方案 |

### 架构

| 组件 | CPU | GPU (CUDA) |
|-----------|-----|------------|
| 光线生成 | ISPC `foreach` 或 `std::execution::par` | CUDA 内核 —— 每个像素一个线程 |
| 光线-球体求交 | 暴力循环 | `__device__` 函数 |
| 路径追踪（5 次弹射） | GGX 微表面 BRDF | GGX 微表面 BRDF |
| 随机数生成 | PCG Hash | PCG Hash（`__device__`） |
| 俄罗斯轮盘赌 | 3 次弹射之后 | 3 次弹射之后 |
| 显示 | Peanut::Image (Vulkan) | Vulkan–CUDA 外部内存与信号量，并带 D2H 回退 |

**GPU 内核布局**：16×16 线程块，每个像素对应一个 CUDA 线程。

## 快速开始

Windows x64：安装 [Xmake](https://xmake.io/) 3.1.3 或更高版本、支持 C++23 的 MSVC 生成工具以及 Windows SDK。交互式渲染器还需要 [Vulkan SDK](https://vulkan.lunarg.com/)（`VULKAN_SDK`）以及支持动态渲染（dynamic rendering）和 synchronization2 的 Vulkan 1.3 驱动。CI 使用的 SDK 为 1.4.370.0，但不需要 1.4 驱动。不需要 Visual Studio IDE，也不需要 .NET。

```powershell
git clone --recursive https://github.com/Cle2ment/RayTracing.git
cd RayTracing
xmake f -m release -y
xmake build RayTracing
xmake run RayTracing
```

## 构建与运行

在任意终端中，从仓库根目录运行下面的命令。或者，`scripts\Setup.bat` 会初始化缺失的子模块并构建 Release 版本。重新构建前请先关闭应用。

```powershell
xmake f -m debug -y
xmake build RayTracing
xmake run RayTracing
```

### 加速与编辑器支持

Xmake 会记住配置的选项。`--rt_cuda=detect`（默认）会检查已配置的 SDK、`CUDA_PATH` 或 PATH 中的 `nvcc.exe`。`--rt_cuda=on` 强制要求 CUDA；可使用 `--cuda="C:\path\to\toolkit"` 指定具体的安装位置。NVCC 以 C++20 编译设备代码。请选择支持所配置架构（包括 `sm_120`）的工具包。

```powershell
# CPU-only
xmake f -m release --rt_cuda=off -y
xmake build RayTracing

# Restore auto-detection
xmake f -m release --rt_cuda=detect -y
xmake build RayTracing
```

OptiX 为可选项（`OptiX_ROOT`、`OPTIX_PATH` 或默认的 ProgramData 安装位置）。要使用 AVX2 SIMD，请在配置之前解压 ISPC，使 `vendor/ispc/bin/ispc.exe` 存在
