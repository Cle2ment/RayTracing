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

基于 [Peanut](https://github.com/Cle2ment/Peanut) 应用框架，使用 C++23 构建的实时交互式路径追踪器。**通过 NVIDIA CUDA 进行 GPU 加速**，**通过 Intel ISPC 进行 CPU 加速**——当 CUDA 可用时，整个路径追踪管线在 GPU 上运行；否则通过 ISPC（AVX2）进行 CPU SIMD 回退。

### 渲染后端

| 后端 | 加速方式 | 使用条件 |
|---------|-------------|-----------|
| **CUDA GPU** | NVIDIA GPU (SM 7.5+) | 检测到 CUDA 工具链 |
| **ISPC CPU** | AVX2 SIMD | 检测到 `vendor/ispc/bin/ispc.exe` |
| **C++ CPU** | `std::execution::par` 多线程 | 回退方案 |

### 架构

| 组件 | CPU | GPU (CUDA) |
|-----------|-----|------------|
| 光线生成 | ISPC `foreach` 或 `std::execution::par` | CUDA 内核——每个像素一个线程 |
| 光线-球体相交 | 暴力循环 | `__device__` 函数 |
| 路径追踪（5 次反弹） | GGX 微表面 BRDF | GGX 微表面 BRDF |
| 随机数生成 | PCG Hash | PCG Hash (`__device__`) |
| 俄罗斯轮盘赌 | 3 次反弹后 | 3 次反弹后 |
| 显示 | Peanut::Image (Vulkan) | Peanut::Image (Vulkan)，通过 D2H 拷贝 |

**GPU 内核布局**：16×16 线程块，每个像素对应一个 CUDA 线程。

## 快速开始

Windows x64 需要 [Xmake](https://xmake.io/) 3.1.3 或更新版本、支持 C++23 的 MSVC 生成工具和 Windows SDK。交互式渲染器还需要 [Vulkan SDK](https://vulkan.lunarg.com/)（`VULKAN_SDK`）。无需 Visual Studio IDE 或 .NET。

```powershell
git clone --recursive https://github.com/Cle2ment/RayTracing.git
cd RayTracing
xmake f -m release -y
xmake build RayTracing
xmake run RayTracing
```

## 构建与运行

在任意终端从仓库根目录执行以下命令。也可以运行 `scripts\Setup.bat`，它会补齐缺失的子模块并构建 Release。重新构建前请关闭程序。

```powershell
xmake f -m debug -y
xmake build RayTracing
xmake run RayTracing
```

### 加速选项与编辑器

Xmake 会保留配置。默认的 `--rt_cuda=detect` 检查已配置的 SDK、`CUDA_PATH` 或 PATH 中的 `nvcc.exe`。`--rt_cuda=on` 要求 CUDA 可用；可用 `--cuda="C:\path\to\toolkit"` 指定安装目录。NVCC 按 C++20 编译设备代码。请选用支持项目目标架构（包括 `sm_120`）的工具链。

```powershell
# 仅 CPU
xmake f -m release --rt_cuda=off -y
xmake build RayTracing

# 恢复自动检测
xmake f -m release --rt_cuda=detect -y
xmake build RayTracing
```

OptiX 可选，通过 `OptiX_ROOT`、`OPTIX_PATH` 或 ProgramData 下的默认安装位置检测。若要启用 AVX2，请在配置前解压 ISPC，确保 `vendor/ispc/bin/ispc.exe` 存在。没有 ISPC 时会使用并行 C++。生成的头文件与对象文件位于 `build/` 内。

先构建一次 `RayTracing`，再用 Winc 或其他 clangd 客户端打开仓库。构建时 Xmake 会根据输入变化更新根目录的 `compile_commands.json`。提交 `.clangd`，不提交编译数据库。更换 SDK 后执行 `xmake f -c -m release -y` 并重新构建。需要 VS 工程时可单独执行 `xmake project -k vsxmake -y -m release`。

## 文件结构

```
RayTracing/
├── RayTracing/src/             # 应用程序源代码
│   ├── PeanutApp.cpp           # 入口点、ImGui 界面、场景设置
│   ├── Renderer.h/cpp          # 渲染器（CPU/GPU/ISPC 调度）
│   ├── Camera.h/cpp            # FPS 相机，光线方向预计算
│   ├── Ray.h                   # Ray 结构体
│   ├── Scene.h                 # 材质、球体、场景数据
│   ├── PathTracer.ispc         # ISPC SIMD 路径追踪内核
│   ├── CUDATypes.cuh           # GPU 数据结构
│   ├── CUDARenderer.cuh        # GPU 内核 + 设备函数
│   ├── CUDARenderer.cu         # CUDA 宿主包装器（C 链接）
│   ├── CUDARenderer.h          # 宿主 C++ 接口 + 打包辅助函数
│   ├── VkCUDAInterop.h/cpp     # Vulkan-CUDA 零拷贝内存共享
│   └── OptiXDenoiser.h/cpp     # OptiX AI 去噪器集成
├── xmake.lua                   # 构建配置（CUDA + ISPC + OptiX 检测）
├── scripts/
│   ├── Setup.bat               # 构建 Release
│   └── golden/                  # Python 黄金图像测试（由 uv 管理）
│       ├── pyproject.toml
│       ├── test_golden.py        # SSIM/MSE 回归测试
│       └── uv.lock
├── test/golden/                 # CPU 参考图像
├── RayTracing/tools/            # 无头渲染器
│   └── GoldenRenderer.cpp       # 用于 CI 的命令行 CPU 路径追踪器
├── Peanut/                     # Git 子模块（独立分支，可修改以进行通用改进）
│   ├── Peanut/src/             # Peanut 框架
│   ├── vendor/GLFW/            # GLFW 窗口管理
│   ├── vendor/imgui/           # ImGui 界面库
│   └── vendor/glm/             # GLM 数学库
├── .clangd                    # clangd + compile_commands.json
└── .github/workflows/          # CI/CD（构建、测试、黄金图像、发布）
```

## 快捷键

| 按键 | 操作 |
|-----|--------|
| 鼠标右键 + 拖动 | 旋转相机 |
| W/A/S/D | 移动相机 |
| Q/E | 向下/向上移动 |
| 渲染按钮 | 触发重新渲染 |
| 累积（Accumulate） | 切换渐进式渲染 |
| 重置（Reset） | 清空累积缓冲区 |

## 测试

### 单元测试
```bash
xmake build RayTracing_test && xmake run RayTracing_test
# 28 个 Catch2 测试：GGX BRDF、TraceRay、PCGHash、ConvertToRGBA 等
```

### 黄金图像回归测试
```bash
xmake build GoldenRenderer
cd scripts/golden
uv sync                    # 安装依赖（numpy, scikit-image, Pillow）
uv run python test_golden.py    # 与黄金图像比较
uv run python test_golden.py --generate  # 生成新的黄金图像
```
CI 在自一致性模式下运行黄金测试：在同一运行中渲染两次并比较 SSIM。

## 演示

![随机采样](/screenshots/example-random.png)
![累积](/screenshots/example-accumulate.png)

## 故障排除

| 现象 | 原因 | 解决方案 |
|---------|-------|----------|
| 找不到 `Peanut\Peanut\src\...` | 子模块未初始化 | `git submodule update --init --recursive` |
| 视口为黑色 | CUDA 架构不匹配 | 检查 GPU 是否支持 `xmake.lua` 中的 `sm_XX` |
| `no kernel image is available` | nvcc 未针对您的 GPU 生成代码 | 在 `xmake.lua` 中添加匹配的 `add_cugencodes("compute_XX", "sm_XX")` |
| `cannot match add_files("Peanut\Peanut\src\**.cpp")` | 未运行 `git submodule update --init` | 见上第一行 |

## 许可证

MIT 许可证。详见 [LICENSE](LICENSE)。

## 版权

版权所有 (c) 2026 Cle2ment
