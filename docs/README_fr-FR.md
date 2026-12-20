# Ray Tracing : Démo RT accélérée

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

## Vue d'ensemble

Un path tracer interactif en temps réel construit avec C++23 sur le framework d'application [Peanut](https://github.com/Cle2ment/Peanut). **Accéléré par GPU via NVIDIA CUDA** et **accéléré par CPU via Intel ISPC** — l'ensemble du pipeline de path tracing s'exécute sur le GPU lorsque CUDA est disponible, avec un repli SIMD sur CPU via ISPC (AVX2).

### Backends de rendu

| Backend | Accélération | Quand utilisé |
|---------|-------------|-----------|
| **CUDA GPU** | NVIDIA GPU (SM 7.5+) | CUDA Toolkit détecté |
| **ISPC CPU** | AVX2 SIMD | `vendor/ispc/bin/ispc.exe` détecté |
| **C++ CPU** | `std::execution::par` multithreadé | Repli |

### Architecture

| Composant | CPU | GPU (CUDA) |
|-----------|-----|------------|
| Génération de rayons | ISPC `foreach` ou `std::execution::par` | Noyau CUDA — un thread par pixel |
| Intersection rayon-sphère | Boucle par force brute | Fonction `__device__` |
| Path Tracing (5 rebonds) | GGX Microfacet BRDF | GGX Microfacet BRDF |
| Génération de nombres aléatoires | PCG Hash | PCG Hash (`__device__`) |
| Roulette russe | Après 3 rebonds | Après 3 rebonds |
| Affichage | Peanut::Image (Vulkan) | Mémoire externe et sémaphores Vulkan–CUDA, avec repli D2H |

**Agencement du noyau GPU** : blocs de threads 16×16, un thread CUDA par pixel.

## Démarrage rapide

Windows x64 : installez [Xmake](https://xmake.io/) 3.1.3 ou plus récent, les MSVC Build Tools avec prise en charge de C++23 et le Windows SDK. Le moteur de rendu interactif nécessite également le [Vulkan SDK](https://vulkan.lunarg.com/) (`VULKAN_SDK`) et un pilote Vulkan 1.3 avec dynamic rendering et synchronization2. Le SDK utilisé en CI est 1.4.370.0 ; un
