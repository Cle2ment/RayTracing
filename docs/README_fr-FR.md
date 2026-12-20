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

## Aperçu

Un traceur de chemins interactif en temps réel construit avec C++23 sur le framework applicatif [Peanut](https://github.com/Cle2ment/Peanut). **Accéléré sur GPU via NVIDIA CUDA** et **accéléré sur CPU via Intel ISPC** — l'ensemble du pipeline de tracé de chemins s'exécute sur le GPU lorsque CUDA est disponible, avec un repli sur le SIMD CPU via ISPC (AVX2).

### Backends de rendu

| Backend | Accélération | Utilisé quand |
|---------|-------------|-----------|
| **CUDA GPU** | NVIDIA GPU (SM 7.5+) | CUDA Toolkit détecté |
| **ISPC CPU** | SIMD AVX2 | `vendor/ispc/bin/ispc.exe` détecté |
| **C++ CPU** | `std::execution::par` multi-threadé | Repli |

### Architecture

| Composant | CPU | GPU (CUDA) |
|-----------|-----|------------|
| Génération de rayons | ISPC `foreach` ou `std::execution::par` | Noyau CUDA — un thread par pixel |
| Intersection rayon-sphère | Boucle exhaustive | Fonction `__device__` |
| Tracé de chemins (5 rebonds) | BRDF microfacet GGX | BRDF microfacet GGX |
| Génération de nombres aléatoires | PCG Hash | PCG Hash (`__device__`) |
| Roulette russe | Après 3 rebonds | Après 3 rebonds |
| Affichage | Peanut::Image (Vulkan) | Mémoire externe et sémaphores Vulkan–CUDA, avec repli D2H |

**Disposition du noyau GPU** : blocs de threads 16×16, un thread CUDA par pixel.

## Démarrage rapide

Windows x64 : installez [Xmake](https://xmake.io/) 3.1.3 ou plus récent, les MSVC Build Tools avec prise en charge de C++23 et le Windows SDK. Le moteur de rendu interactif nécessite également le [Vulkan SDK](https://vulkan.lunarg.com/) (`VULKAN_SDK`) ainsi qu'un pilote Vulkan 1.3 avec dynamic rendering et synchronization2. Le SDK utilisé en CI est 1.4.370.0 ; un pilote 1.4 n'est pas requis.

```powershell
git clone --recursive https://github.com/Cle2ment/RayTracing.git
cd RayTracing
xmake f -m release -y
xmake build RayTracing
xmake run RayTracing
```

## Compilation et exécution

Exécutez les commandes ci-dessous depuis la racine du dépôt, dans n'importe quel terminal. Vous pouvez aussi utiliser `scripts\Setup.bat`, qui initialise les sous-modules manquants et compile en Release. Fermez l'application avant de recompiler.

```powershell
xmake f -m debug -y
xmake build RayTracing
xmake run RayTracing
```

### Accélération et prise en charge de l'éditeur

Xmake mémorise les options. `--rt_cuda=detect` (par défaut) vérifie le SDK configuré, `CUDA_PATH` ou `nvcc.exe` dans le PATH. `--rt_cuda=on` impose CUDA ; utilisez `--cuda="C:\path\to\toolkit"` pour sélectionner une installation précise. NVCC compile le code device en C++20. Choisissez un toolkit prenant en charge les architectures configurées, y compris `sm_120`.

```powershell
# CPU-only
xmake f -m release --rt_cuda=off -y
xmake build RayTracing

# Restore auto-detection
xmake f -m release --rt_cuda=detect -y
xmake build RayTracing
```

OptiX est facultatif (`OptiX_ROOT`, `OPTIX_PATH` ou l'installation par défaut dans ProgramData). Pour le SIMD AVX2, décompressez ISPC afin que `vendor/ispc/bin/ispc.exe` existe avant la configuration. Sans ISPC, le backend CPU utilise le C++ parallèle. Les en-têtes et objets générés se trouvent sous `build/`.

Compilez `RayTracing` une fois avant d'ouvrir le dossier dans Winc ou un autre client clangd. Xmake met à jour le fichier `compile_commands.json` à la racine lors de la compilation quand les entrées changent. Conservez `.clangd` dans Git, pas la base de données générée. Après un changement de SDK, exécutez `xmake f -c -m release -y` puis recompilez.

## Structure des fichiers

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
│   └── golden/                  # Python Golden Image Test (uv managed)
│       ├── pyproject.toml
│       ├── test_golden.py        # SSIM/MSE regression test
│       └── uv.lock
├── test/golden/                 # CPU reference images
├── RayTracing/tools/            # Headless renderer
│   └── GoldenRenderer.cpp       # CLI CPU path tracer for CI
├── Peanut/                     # Git submodule (independent fork, modifiable for general-purpose improvements)
│   ├── Peanut/src/             # Peanut framework
│   ├── vendor/GLFW/            # GLFW windowing
│   ├── vendor/imgui/           # ImGui UI library
│   └── vendor/glm/             # GLM math library
├── .clangd                    # clangd + compile_commands.json
└── .github/workflows/          # CI/CD (build, test, golden image, release)
```

## Raccourcis clavier

| Touche | Action |
|-----|--------|
| Clic droit + glisser | Faire pivoter la caméra |
| W/A/S/D | Déplacer la caméra |
| Q/E | Descendre/monter |
| Bouton Render | Déclencher un nouveau rendu |
| Accumulate | Activer/désactiver le rendu progressif |
| Reset | Vider le tampon d'accumulation |

## Tests

### Tests unitaires
```bash
xmake build RayTracing_test && xmake run RayTracing_test
# 28 Catch2 tests: GGX BRDF, TraceRay, PCGHash, ConvertToRGBA, etc.
```

### Régression par images de référence
```bash
xmake build GoldenRenderer
cd scripts/golden
uv sync                    # Install deps (numpy, scikit-image, Pillow)
uv run python test_golden.py    # Compare against golden images
uv run python test_golden.py --generate  # Generate new golden images
```
La CI exécute golden-test en mode auto-cohérence : elle effectue deux rendus dans la même exécution et compare les SSIM.

## Démonstration

![Échantillonnage aléatoire](/screenshots/example-random.png)
![Image accumulée](/screenshots/example-accumulate.png)

## Dépannage

| Symptôme | Cause | Solution |
|---------|-------|----------|
| `Peanut\Peanut\src\...` introuvable | Sous-module non initialisé | `git submodule update --init --recursive` |
| Fenêtre de rendu noire | Incompatibilité d'architecture CUDA | Vérifiez que le GPU prend en charge `sm_XX` dans `xmake.lua` |
| `no kernel image is available` | nvcc ne cible pas votre GPU | Ajoutez `add_cugencodes("compute_XX", "sm_XX")` correspondant dans `xmake.lua` |
| `cannot match add_files("Peanut\Peanut\src\**.cpp")` | `git submodule update --init` n'a pas été exécuté | Voir la première ligne ci-dessus |

## Licence

Licence MIT. Voir [LICENSE](LICENSE) pour plus de détails.

## Droits d'auteur

Copyright (c) 2026 Cle2ment
