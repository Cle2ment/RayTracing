# Ray Tracing : Démo de Ray Tracing Accéléré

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

## Présentation

Un path tracer interactif temps réel construit en C++23 sur le framework d'application [Peanut](https://github.com/Cle2ment/Peanut). **Accéléré par GPU via NVIDIA CUDA** et **accéléré par CPU via Intel ISPC** — l'ensemble du pipeline de path tracing s'exécute sur le GPU lorsque CUDA est disponible, avec un repli CPU SIMD via ISPC (AVX2).

### Backends de rendu

| Backend | Accélération | Utilisé quand |
|---------|-------------|---------------|
| **CUDA GPU** | GPU NVIDIA (SM 7.5+) | Toolkit CUDA détecté |
| **ISPC CPU** | SIMD AVX2 | `vendor/ispc/bin/ispc.exe` détecté |
| **C++ CPU** | Multi-thread `std::execution::par` | Repli |

### Architecture

| Composant | CPU | GPU (CUDA) |
|-----------|-----|------------|
| Génération de rayons | `foreach` ISPC ou `std::execution::par` | Kernel CUDA — un thread par pixel |
| Intersection Rayon-Sphère | Boucle force brute | Fonction `__device__` |
| Path Tracing (5 rebonds) | BRDF GGX Microfacet | BRDF GGX Microfacet |
| Génération de nombres aléatoires | Hachage PCG | Hachage PCG (`__device__`) |
| Roulette russe | Après 3 rebonds | Après 3 rebonds |
| Affichage | Peanut::Image (Vulkan) | Peanut::Image (Vulkan) via copie D2H |

**Disposition du kernel GPU** : blocs de threads 16×16, un thread CUDA par pixel.

## Démarrage rapide

Sous Windows x64, installez [Xmake](https://xmake.io/) 3.1.3 ou plus récent, les outils MSVC compatibles C++23 et le SDK Windows. Le rendu interactif nécessite aussi le [SDK Vulkan](https://vulkan.lunarg.com/) (`VULKAN_SDK`). Ni l’IDE Visual Studio ni .NET ne sont requis.

```powershell
git clone --recursive https://github.com/Cle2ment/RayTracing.git
cd RayTracing
xmake f -m release -y
xmake build RayTracing
xmake run RayTracing
```

## Build & Exécution

Exécutez ces commandes depuis la racine du dépôt dans un terminal. Autre possibilité : `scripts\Setup.bat` initialise les sous-modules manquants et compile en mode Release. Fermez l’application avant de recompiler.

```powershell
xmake f -m debug -y
xmake build RayTracing
xmake run RayTracing
```

### Accélération et éditeurs

Xmake mémorise les options. Par défaut, `--rt_cuda=detect` recherche le SDK configuré, `CUDA_PATH` ou `nvcc.exe` dans le PATH. `--rt_cuda=on` impose CUDA ; `--cuda="C:\path\to\toolkit"` sélectionne le répertoire du SDK. NVCC compile le code GPU en C++20. Le toolkit doit prendre en charge les architectures ciblées, dont `sm_120`.

```powershell
# CPU uniquement
xmake f -m release --rt_cuda=off -y
xmake build RayTracing

# Rétablir la détection automatique
xmake f -m release --rt_cuda=detect -y
xmake build RayTracing
```

OptiX est facultatif (`OptiX_ROOT`, `OPTIX_PATH` ou installation par défaut sous ProgramData). Pour AVX2, extrayez ISPC avant la configuration afin que `vendor/ispc/bin/ispc.exe` existe. Sans ISPC, le CPU utilise le C++ parallèle. Les en-têtes et objets générés restent sous `build/`.

Compilez `RayTracing` avant d’ouvrir le dépôt dans Winc ou un autre client clangd. Xmake actualise `compile_commands.json` à la racine lors du build si les entrées ont changé. Versionnez `.clangd`, pas la base générée. Après un changement de SDK, lancez `xmake f -c -m release -y` puis recompilez. Export Visual Studio facultatif : `xmake project -k vsxmake -y -m release`.

## Structure des fichiers

```
RayTracing/
├── RayTracing/src/             # Code source de l'application
│   ├── PeanutApp.cpp           # Point d'entrée, interface ImGui, configuration de la scène
│   ├── Renderer.h/cpp          # Rendu (dispatch CPU/GPU/ISPC)
│   ├── Camera.h/cpp            # Caméra FPS, pré-calcul des directions de rayons
│   ├── Ray.h                   # Structure Ray
│   ├── Scene.h                 # Données Material, Sphere, Scene
│   ├── PathTracer.ispc         # Kernel de path tracing SIMD ISPC
│   ├── CUDATypes.cuh           # Structures de données GPU
│   ├── CUDARenderer.cuh        # Kernels GPU + fonctions device
│   ├── CUDARenderer.cu         # Wrappers hôte CUDA (liaison C)
│   ├── CUDARenderer.h          # Interface hôte C++ + fonctions de packing
│   ├── VkCUDAInterop.h/cpp     # Partage mémoire zéro-copie Vulkan-CUDA
│   └── OptiXDenoiser.h/cpp     # Intégration du débruitage AI OptiX
├── xmake.lua                   # Configuration de build (détection CUDA + ISPC + OptiX)
├── scripts/
│   ├── Setup.bat               # Compilation Release
│   └── golden/                  # Test d'image de référence Python (géré par uv)
│       ├── pyproject.toml
│       ├── test_golden.py        # Test de régression SSIM/MSE
│       └── uv.lock
├── test/golden/                 # Images de référence CPU
├── RayTracing/tools/            # Rendu sans interface
│   └── GoldenRenderer.cpp       # Path tracer CPU en ligne de commande pour CI
├── Peanut/                     # Sous-module Git (fork indépendant, modifiable pour des améliorations générales)
│   ├── Peanut/src/             # Framework Peanut
│   ├── vendor/GLFW/            # Gestion des fenêtres GLFW
│   ├── vendor/imgui/           # Bibliothèque d'interface ImGui
│   └── vendor/glm/             # Bibliothèque mathématique GLM
├── .clangd                    # clangd + compile_commands.json
└── .github/workflows/          # CI/CD (build, test, image de référence, release)
```

## Raccourcis clavier

| Touche | Action |
|-------|--------|
| Clic droit + Glisser | Rotation de la caméra |
| W/A/S/D | Déplacement de la caméra |
| Q/E | Descendre/Monter |
| Bouton Render | Déclencher un nouveau rendu |
| Accumulate | Activer le rendu progressif |
| Reset | Effacer le buffer d'accumulation |

## Tests

### Tests unitaires
```bash
xmake build RayTracing_test && xmake run RayTracing_test
# 28 tests Catch2 : GGX BRDF, TraceRay, PCGHash, ConvertToRGBA, etc.
```

### Régression d'image de référence
```bash
xmake build GoldenRenderer
cd scripts/golden
uv sync                    # Installer les dépendances (numpy, scikit-image, Pillow)
uv run python test_golden.py    # Comparer avec les images de référence
uv run python test_golden.py --generate  # Générer de nouvelles images de référence
```
Le CI exécute le test d'image de référence en mode cohérence interne : rendu deux fois dans la même exécution et compare le SSIM.

## Démonstration

![Échantillonnage aléatoire](/screenshots/example-random.png)
![Accumulé](/screenshots/example-accumulate.png)

## Dépannage

| Symptôme | Cause | Solution |
|---------|-------|----------|
| `Peanut\Peanut\src\...` introuvable | Sous-module non initialisé | `git submodule update --init --recursive` |
| Le viewport est noir | Incompatibilité d'architecture CUDA | Vérifiez que le GPU supporte `sm_XX` dans `xmake.lua` |
| `no kernel image is available` | nvcc ne cible pas votre GPU | Ajoutez `add_cugencodes("compute_XX", "sm_XX")` correspondant dans `xmake.lua` |
| `cannot match add_files("Peanut\Peanut\src\**.cpp")` | `git submodule update --init` non exécuté | Voir la première ligne ci-dessus |

## Licence

Licence MIT. Voir [LICENSE](LICENSE) pour les détails.

## Copyright

Copyright (c) 2026 Cle2ment
