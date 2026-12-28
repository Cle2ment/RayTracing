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

[Peanut Studio](editor.md) est l’éditeur RTX pour Windows. Il ouvre les fichiers glTF, GLB et `.rayscene`. Après installation de CUDA, d’OptiX 9.1, de Vulkan, de Rust stable et des sous-modules, exécutez `xmake build peanut-editor` puis `xmake run peanut-editor`. En cadrage automatique, faites glisser la souris avec le bouton droit pour tourner autour du modèle. Le débruitage et le partage CUDA/Vulkan ne concernent que l’affichage. Les modifications sont perdues au changement de scène ou à la fermeture. Pour le rendu hors ligne, consultez le [guide de la CLI RTX](rtx-diagnostics.md).

La cible par défaut `RayTracing` et le repli sur le CPU décrits ci-dessous concernent la démo de sphères.

Un traceur de chemins interactif en temps réel construit avec C++23 sur le framework d'application [Peanut](https://github.com/Cle2ment/Peanut). **Accéléré par GPU via NVIDIA CUDA** et **accéléré par CPU via Intel ISPC** — l'ensemble du pipeline de path tracing s'exécute sur le GPU lorsque CUDA est disponible, avec un repli SIMD CPU via ISPC (AVX2).

### Backends de rendu

| Backend | Accélération | Utilisé quand |
|---------|-------------|-----------|
| **CUDA GPU** | GPU NVIDIA (SM 7.5+) | CUDA Toolkit détecté |
| **ISPC CPU** | SIMD AVX2 | `vendor/ispc/bin/ispc.exe` détecté |
| **C++ CPU** | `std::execution::par` multithreadé | Repli |

### Architecture

| Composant | CPU | GPU (CUDA) |
|-----------|-----|------------|
| Génération de rayons | ISPC `foreach` ou `std::execution::par` | Kernel CUDA — un thread par pixel |
| Intersection rayon-sphère | Boucle par force brute | Fonction `__device__` |
| Path Tracing (5 rebonds) | BRDF microfacet GGX | BRDF microfacet GGX |
| Génération de nombres aléatoires | PCG Hash | PCG Hash (`__device__`) |
| Roulette russe | Après 3 rebonds | Après 3 rebonds |
| Affichage | Peanut::Image (Vulkan) | Mémoire externe et sémaphores Vulkan–CUDA, avec repli D2H |

**Disposition du kernel GPU** : blocs de threads 16×16, un thread CUDA par pixel.

## Démarrage rapide

Windows x64 : installez [Xmake](https://xmake.io/) 3.1.3 ou plus récent, les MSVC Build Tools avec prise en charge de C++23 et le Windows SDK. Le moteur de rendu interactif nécessite également le [Vulkan SDK](https://vulkan.lunarg.com/) (`VULKAN_SDK`) et un pilote Vulkan 1.3 avec dynamic rendering et synchronization2. Le SDK de la CI est 1.4.370.0 ; un pilote 1.4 n'est pas requis.

```powershell
git clone --recursive https://github.com/Cle2ment/RayTracing.git
cd RayTracing
.\scripts\Setup.bat
xmake run RayTracing
```

## Compilation et exécution

Exécutez les commandes ci-dessous depuis la racine du dépôt. `scripts\Setup.bat` initialise les sous-modules manquants, configure l'accélération ISPC facultative et compile en Release. Fermez l'application avant de recompiler.

Xmake installe GLM 1.0.3, GLFW 3.4, stb 2026.03.18 et Catch2 3.11.0 depuis xrepo. Mettez à jour les versions des paquets partagés à la fois dans `xmake.lua` et `Peanut/xmake.lua` ; seule la cible de test lie Catch2.

```powershell
xmake f -m debug -y
xmake build RayTracing
xmake run RayTracing
```

### Synchronisation du fork Peanut

Peanut suit `Cle2ment/Peanut` sur `master`. Les clones récursifs neufs et la CI utilisent le commit enregistré par RayTracing. Les compilations locales utilisent l'arbre de travail actuel de Peanut sans pull ni changement de branche.

Pour mettre à jour un checkout propre, exécutez ces commandes depuis la racine de RayTracing. Si vous avez du travail local dans Peanut ou ImGui, terminez-le d'abord.

```powershell
git -C Peanut switch master
git -C Peanut pull --ff-only origin master
git -C Peanut submodule update --init --recursive
.\scripts\Setup.bat
```

ImGui reste à la révision sélectionnée par Peanut. Après avoir vérifié la compilation, indexez la nouvelle révision avec `git add Peanut`. Si vous avez également modifié Peanut, publiez son commit avant de partager la mise à jour de RayTracing.

### Accélération et prise en charge de l'éditeur

Xmake mémorise les options. `--rt_cuda=detect` (par défaut) vérifie le SDK configuré, `CUDA_PATH` ou `nvcc.exe` dans le PATH. `--rt_cuda=on` exige CUDA ; utilisez `--cuda="C:\path\to\toolkit"` pour sélectionner une installation spécifique. NVCC compile le code device en C++20. Choisissez un toolkit prenant en charge les architectures configurées, y compris `sm_120`.

```powershell
# CPU-only
xmake f -m release --rt_cuda=off -y
xmake build RayTracing

# Restore auto-detection
xmake f -m release --rt_cuda=detect -y
xmake build RayTracing
```

OptiX est facultatif (`OptiX_ROOT`, `OPTIX_PATH` ou l'installation par défaut dans ProgramData). Setup et la CI utilisent `scripts/Install-ISPC.ps1` pour télécharger ISPC 1.30.0 et vérifier l'archive avec SHA-256. Setup préserve tout `vendor/ispc/bin/ispc.exe` existant. Les compilations Xmake directes ne téléchargent pas ISPC : sans lui, le backend CPU utilise le C++ parallèle. Les en-têtes et objets générés se trouvent sous `build/`.

Compilez `RayTracing` une fois avant d'ouvrir le dossier dans Winc ou un autre client clangd. Xmake actualise le `compile_commands.json` racine lors de la compilation lorsque les entrées changent. Conservez `.clangd` dans Git, pas la base de données générée. Après un changement de SDK, exécutez `xmake f -c -m release -y` et recompilez.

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
```

### Régression par images de référence
```bash
xmake build GoldenRenderer
cd scripts/golden
uv sync                    # Install deps (numpy, scikit-image, Pillow)
uv run python test_golden.py    # Compare against golden images
uv run python test_golden.py --generate  # Generate new golden images
```
La CI exécute golden-test en mode auto-cohérence : effectue deux rendus dans la même exécution et compare les SSIM.

## Démonstration

![Échantillonnage aléatoire](/screenshots/example-random.png)
![Accumulé](/screenshots/example-accumulate.png)

## Dépannage

| Symptôme | Cause | Solution |
|---------|-------|----------|
| `Peanut\Peanut\src\...` introuvable | Sous-module non initialisé | `git submodule update --init --recursive` |
| La fenêtre d'affichage est noire | Incompatibilité d'architecture CUDA | Vérifiez que le GPU prend en charge `sm_XX` dans `xmake.lua` |
| `no kernel image is available` | nvcc ne cible pas votre GPU | Ajoutez le `add_cugencodes("compute_XX", "sm_XX")` correspondant dans `xmake.lua` |

## Licence

Licence MIT. Voir [LICENSE](LICENSE) pour plus de détails.

## Droits d'auteur

Copyright (c) 2026 Cle2ment
