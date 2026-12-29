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

Peanut Studio est un éditeur de scènes et un moteur de tracé de chemins pour Windows et NVIDIA RTX. Importez un modèle texturé exporté depuis Blender, éclairez-le avec un environnement HDR, modifiez ses instances et enregistrez un projet portable. L’éditeur et `peanut.exe` utilisent le même intégrateur OptiX.

![Appareil photo texturé rendu avec Peanut Studio](/screenshots/studio-camera.png)

## Ouvrir une scène

Téléchargez `PeanutStudio-camera-example.zip` depuis la [page des versions](https://github.com/Cle2ment/RayTracing/releases). Cette archive contient deux projets modifiables, pas l’application. Décompressez-la en conservant les deux dossiers `assets-*`, puis déposez `camera-wide.peanut` ou `camera-pair.peanut` dans Studio pour ouvrir la vue correspondante.

Si la version propose l’archive `PeanutStudio-*-win64.zip`, extrayez-la en entier et lancez `peanut-editor.exe`. Sinon, suivez les instructions de compilation ci-dessous. Conservez ensemble le compilateur de ressources, `Probe.ptx`, les DLL et les licences. Il faut Windows x64, une carte NVIDIA RTX, un pilote compatible avec CUDA 13.5 et OptiX 9.1 et l’environnement d’exécution Vulkan. Les outils de compilation ne sont pas nécessaires pour utiliser l’archive.

1. Déposez un modèle statique `.glb` ou `.gltf` dans la fenêtre, éventuellement avec un fichier `.hdr`. Respectez l’arborescence d’origine des tampons et textures externes. Sans HDR, une nouvelle session démarre avec un éclairage neutre.
2. En mode **Auto frame**, faites glisser avec le bouton droit pour tourner autour du modèle et utilisez la molette pour zoomer. Cliquez sur le modèle, puis sur **Inspector → Object → Duplicate**. Modifiez la couleur de base d’un matériau de la copie. L’original garde son matériau.
3. Attendez la fin du rendu de l’aperçu, puis appuyez sur `Ctrl+S`. Enregistrez `camera.peanut` dans un nouveau dossier. Pour déplacer le projet, copiez tout le dossier, y compris **tous** ses sous-dossiers `assets-*`. Pour le rouvrir, sélectionnez uniquement le fichier `.peanut`.

![Deux instances de couleurs différentes, à 256 échantillons par pixel](/screenshots/studio-pair.png)

## Rendre un projet enregistré

Exécutez ces commandes depuis le dossier décompressé ou `build/windows/x64/release`. Utilisez de nouveaux noms de sortie à chaque rendu. La première commande reprend la caméra et l’échantillonnage du projet. La seconde change la définition et le nombre d’échantillons pour ce rendu uniquement.

```powershell
.\peanut.exe render "C:\Scenes\camera.peanut" --output camera.exr --preview camera.png
.\peanut.exe render "C:\Scenes\camera.peanut" --width 1280 --height 960 --samples 256 --aovs --output final.exr --preview final.png
```

L’EXR contient les valeurs RVB linéaires avant exposition et débruitage. Le PNG applique l’exposition, la compression tonale de Reinhard et le codage sRGB. Le projet définit son environnement. Pour un instantané `.rayscene`, indiquez le fichier HDR avec `--environment`. Aucun des deux programmes RTX ne bascule sur la démo de sphères sur CPU.

## Compiler les sources

Installez [Xmake](https://xmake.io/) 3.1.3 ou ultérieur, les outils de compilation MSVC avec prise en charge de C++23, le SDK Windows et Rust stable via rustup. Le compilateur de ressources est un outil CPU distinct que Cargo construit à partir du fichier de verrouillage.

La CI utilise CUDA Toolkit 13.5.0 (`CUDA_PATH`), les [en-têtes OptiX 9.1](https://github.com/NVIDIA/optix-dev/tree/v9.1.0) (`OptiX_ROOT` désigne le dossier contenant `include`) et le [SDK Vulkan](https://vulkan.lunarg.com/) 1.4.370.0 (`VULKAN_SDK`). L’interface requiert un pilote Vulkan 1.3 avec rendu dynamique et synchronization2.

Les pilotes et les SDK ne sont pas inclus dans les sources. Procurez-vous-les auprès de leurs éditeurs et respectez leurs licences.

Clonez le dépôt et ses sous-modules avec la commande ci-dessous. Les archives de sources générées par GitHub ne contiennent ni Peanut ni Dear ImGui.

```powershell
git clone --recursive https://github.com/Cle2ment/RayTracing.git
cd RayTracing
.\scripts\Setup.bat
xmake run
```

`Setup.bat` initialise les sous-modules manquants, exige CUDA et compile Studio et la CLI en mode Release. `xmake build` et `xmake run` ciblent `peanut-editor` par défaut. Pour ne recompiler que la CLI, lancez `xmake build peanut-cli`. Fermez les programmes avant de les recompiler.

Xmake résout GLM, GLFW, stb et Catch2 via xrepo et actualise `compile_commands.json` pour clangd. Après un changement de SDK, exécutez `xmake f -c -m release --rt_cuda=on -y` puis recompilez. Conservez la révision de [Peanut](https://github.com/Cle2ment/Peanut) enregistrée dans le dépôt et celle d’ImGui fixée par Peanut.

## Tests et démo de sphères

Pour tester sur CPU sans les SDK NVIDIA, nommez les cibles explicitement. Le test des projets requiert aussi Rust et une scène de test, comme indiqué dans le [guide de l’éditeur](/docs/editor.md). Xmake conserve la configuration.

```powershell
xmake f -m release --rt_cuda=off -y
xmake build RayTracing_test
xmake run RayTracing_test
xmake build peanut-workspace-check
xmake run peanut-workspace-check
xmake f -m release --rt_cuda=detect -y
```

La [démo de sphères](/screenshots/example-accumulate.png) reste disponible avec `xmake build RayTracing` et `xmake run RayTracing`. Sa fenêtre Vulkan accepte le glisser droit, WASD et Q/E. Seul ce moteur peut passer de CUDA au CPU. Le calcul sur CPU utilise ISPC si `vendor/ispc/bin/ispc.exe` était présent à la compilation et si le système prend en charge AVX2. Sinon, il utilise du C++ parallèle. Pour installer le compilateur facultatif, lancez `.\scripts\Install-ISPC.ps1` avant de configurer le projet.

## Guides techniques

- [Commandes de l’éditeur et tests RTX](/docs/editor.md) · [Format et récupération des projets](/docs/studio-project.md) · [CLI et canaux EXR](/docs/rtx-diagnostics.md)
- [Fonctionnalités glTF prises en charge](/tools/peanut-assets/README.md) · [Format des instantanés](/docs/scene-packet.md) · [Modèles Lean et tests différentiels](/verification/README.md)
- [Création et vérification des archives Windows](/docs/distribution.md) · [Mentions relatives aux composants tiers](/docs/third-party-notices.txt)

[Licence MIT](/LICENSE) · Copyright (c) 2026 Cle2ment
