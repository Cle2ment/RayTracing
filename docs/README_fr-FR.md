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

Peanut Studio est un éditeur et un traceur de chemins Windows pour NVIDIA RTX. Importez un export Blender texturé, éclairez-le avec un environnement HDR, modifiez les instances et enregistrez un projet portable. L'éditeur et `peanut.exe` rendent la même scène avec le même intégrateur OptiX.

![Une caméra texturée rendue dans Peanut Studio](/screenshots/studio-camera.png)

## Ouvrir une scène

Téléchargez `PeanutStudio-camera-example.zip` depuis [Releases](https://github.com/Cle2ment/PeanutStudio/releases). Il contient deux projets modifiables, pas l'application. Extrayez-le en conservant les deux dossiers `assets-*` intacts. Déposez `camera-wide.peanut` ou `camera-pair.peanut` dans Studio pour ouvrir la vue correspondante.

Si la version publiée inclut une archive d'application `PeanutStudio-*-win64.zip`, extrayez-la entièrement et lancez `peanut-editor.exe`. Sinon, suivez les instructions de compilation ci-dessous. Gardez le compilateur d'assets, `Probe.ptx`, les DLL et les licences ensemble. Vous avez besoin de Windows x64, d'une NVIDIA RTX, d'un pilote compatible avec CUDA 13.5 et OptiX 9.1, ainsi que du runtime Vulkan. L'exécution du paquet ne nécessite pas les outils de compilation.

1. Déposez un fichier `.glb` ou `.gltf` statique dans la fenêtre. Conservez les tampons et textures externes dans leurs dossiers d'origine par rapport au modèle. Pour un éclairage de studio neutre et des reflets de softbox, déposez [Studio Small 09](/examples/lighting/studio_small_09_1k.hdr) avec le modèle ou sélectionnez **HDR** (**Open HDR** dans les fenêtres étroites). Sans fichier HDR, une nouvelle session démarre avec un éclairage neutre uniforme.
2. Faites un clic droit-glisser pour orbiter en mode **Auto frame** et utilisez la molette pour zoomer. Cliquez sur le modèle, puis choisissez **Inspector → Object → Duplicate instance**. Sélectionnez un emplacement de matériau sur la copie et modifiez sa couleur de base. L'original conserve son matériau.
3. Définissez la résolution de sortie sous **Inspector → Scene → Output**. Choisissez un préréglage ou saisissez les deux dimensions et appuyez sur **Apply size**. L'indication **Preview** affiche les pixels rendus dans la fenêtre d'affichage, et non la taille de sortie enregistrée. Par exemple, un projet 3840×2160 s'affiche en aperçu à 1280×720 au repos et à 640×360 pendant l'orbite.
4. Attendez que l'aperçu se stabilise et appuyez sur `Ctrl+S`. Enregistrez sous `camera.peanut` dans un nouveau dossier. Pour déplacer le projet, copiez ce dossier, y compris **tous** ses répertoires `assets-*`. Rouvrez le fichier `.peanut` seul.

![Deux instances avec des couleurs de base différentes, rendues à 256 échantillons par pixel](/screenshots/studio-pair.png)

## Rendre un projet enregistré

Exécutez depuis le répertoire extrait ou `build/windows/x64/release`. Utilisez un nouveau nom de sortie pour chaque rendu. La première commande utilise la résolution de sortie, la caméra et les paramètres d'échantillonnage enregistrés. La seconde remplace la résolution et l'échantillonnage pour ce rendu uniquement.

```powershell
.\peanut.exe render "C:\Scenes\camera.peanut" --output camera.exr --preview camera.png
.\peanut.exe render "C:\Scenes\camera.peanut" --width 1280 --height 960 --samples 256 --aovs --output final.exr --preview final.png
```

EXR stocke le RVB linéaire avant l'exposition et le débruitage. PNG applique l'exposition, le mappage tonal de Reinhard et l'encodage sRGB. Un projet fournit son propre environnement. Pour un instantané `.rayscene`, passez `--environment` et un chemin vers un fichier HDR. Aucun des deux programmes RTX ne se rabat sur la démo de sphère sur CPU.

## Compiler depuis les sources

Installez [Xmake](https://xmake.io/) 3.1.3 ou ultérieur, les MSVC Build Tools avec prise en charge de C++23, le Windows SDK et Rust stable via rustup. Le compilateur d'assets est un outil CPU distinct compilé avec Cargo et son fichier de verrouillage. L'éditeur et la démo de sphère partagent un [frontend CPUI](/src/ui/Cargo.toml) compilé avec Rust stable. Le compositeur utilise `glslc` du Vulkan SDK.

La compilation CI utilise CUDA Toolkit 13.5.0 (`CUDA_PATH`), les [en-têtes OptiX 9.1](https://github.com/NVIDIA/optix-dev/tree/v9.1.0) (`OptiX_ROOT` pointe vers le répertoire contenant `include`) et le [Vulkan SDK](https://vulkan.lunarg.com/) 1.4.370.0 (`VULKAN_SDK`). L'interface graphique nécessite un pilote Vulkan 1.3 avec le rendu dynamique et synchronization2.

La version source n'inclut pas les pilotes ni les SDK de développement. Obtenez-les auprès de leurs fournisseurs selon leurs licences respectives.

Clonez récursivement comme indiqué ci-dessous. Les archives source de GitHub omettent le sous-module Peanut.

```powershell
git clone --recursive https://github.com/Cle2ment/PeanutStudio.git
cd PeanutStudio
.\scripts\Setup.bat
xmake run
```

`Setup.bat` initialise les sous-modules manquants, exige CUDA et compile Studio et la CLI en mode Release. `xmake build` et `xmake run` utilisent `peanut-editor` par défaut. Pour recompiler uniquement la CLI, utilisez `xmake build peanut-cli`. Fermez les programmes en cours d'exécution avant de recompiler.

[Xmake](/xmake/options.lua) récupère GLM, GLFW, stb et le framework de tests Catch2 depuis xrepo. Aucun répertoire `vendor/` à la racine n'est nécessaire. Conservez [Peanut](https://github.com/Cle2ment/Peanut) au commit enregistré par Studio.

Après avoir changé de SDK, exécutez `xmake f -c -m release --rt_cuda=on -y` et recompilez. Xmake actualise `compile_commands.json` pour clangd.

## Tests et démo de sphère

Pour exécuter les tests CPU sans SDK NVIDIA, sélectionnez explicitement les cibles. La vérification du projet nécessite aussi Rust et une fixture, comme décrit dans le [guide de l'éditeur](/docs/editor.md). Xmake mémorise la configuration.

```powershell
xmake f -m release --rt_cuda=off -y
xmake build peanut-spheres-check
xmake run peanut-spheres-check
xmake build peanut-workspace-check
xmake run peanut-workspace-check
xmake f -m release --rt_cuda=detect -y
```

Studio et la CLI décodent les images HDR en C++ par défaut. Pour les lignes de balayage RGBE planaires, sélectionnez `--rt_rgbe=zig` avec Zig dans `PATH` ou `--rt_rgbe=asm` pour les noyaux Windows x64 compilés avec `ml64`. Ce dernier sélectionne AVX-512F, AVX2 ou le C++ scalaire à l'exécution. Revenez en arrière avec `--rt_rgbe=cpp`. Voir [vérifications et formatage du décodeur](/docs/editor.md#hdr-解码器).

Compilez la [démo de sphère](/screenshots/example-accumulate.png) dans [examples/spheres](/examples/spheres) avec `xmake build peanut-spheres`, puis lancez-la avec `xmake run peanut-spheres`. Sa fenêtre Vulkan prend en charge le clic droit-glisser, WASD et Q/E. Seul ce moteur de rendu peut se rabattre de CUDA vers le CPU.

Le moteur de rendu CPU de la démo utilise `--rt_sphere_simd=detect` par défaut. Sous Windows x64, Xmake inclut le noyau Zig s'il trouve `zig.exe` dans `PATH`. Choisissez `zig` pour exiger le compilateur ou `cpp` pour compiler uniquement le chemin C++ parallèle. Le noyau ne s'exécute que sur les CPU dotés d'AVX2 et FMA ; les autres CPU utilisent C++. Cette option est indépendante de `rt_rgbe`.

## Guides techniques

- [Contrôles de l'éditeur et vérifications RTX](/docs/editor.md) · [Format de projet et récupération](/docs/studio-project.md) · [CLI et canaux EXR](/docs/rtx-diagnostics.md)
- [Fonctionnalités glTF prises en charge](/tools/peanut-assets/README.md) · [Format d'instantané](/docs/scene-packet.md) · [Modèles allégés et tests différentiels](/verification/README.md)
- [Packaging Windows et vérifications de version](/docs/distribution.md) · [Mentions tierces](/docs/third-party-notices.txt)

[Licence MIT](/LICENSE) · Copyright (c) 2026 Cle2ment
