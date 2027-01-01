# Peanut Studio 的 Windows 发行包

## 运行与校验

完整解压 Windows x64 包，启动 `peanut-editor.exe`。运行需要 NVIDIA RTX、兼容 CUDA 13.5 和 OptiX 9.1 的驱动，以及支持 Vulkan 1.3 动态渲染和 synchronization2 的运行时。不要求安装开发 SDK、Xmake、Rust 或 Python。

| 文件 | 用途 |
| --- | --- |
| `peanut-editor.exe` | 默认的 [Studio 编辑器](editor.md) |
| `peanut.exe` | [离线渲染与诊断](rtx-diagnostics.md) |
| `peanut-assets.exe` | 导入 GLB、glTF，重开引用它们的工程 |
| `Probe.ptx` | Studio 和 CLI 共用的 OptiX 设备程序 |
| `peanut-spheres.exe` | 独立的球体示例，不是 RTX 失败后的备用入口 |
| 运行库 DLL、`LICENSE`、`licenses/` | 由二进制依赖和许可清单确定，不能只拷贝 EXE |
| `build-info.txt`、`SHA256SUMS` | 记录版本、构建特征和逐文件 SHA-256；清单自身不计入清单 |

先将 ZIP 的 SHA-256 与可信渠道公布的值核对。源码中的 `Test-StudioPackage.ps1` 还可以检查解压后的必需文件、元数据、文件集合和内容。它能检测漏件、额外文件和传输损坏，不能代替发布者签名。

## 从本地源码打包

使用 PowerShell 7、Git、MSVC x64 编译工具和可再发行运行库、[源码构建所需的 SDK](../README.md#build-from-source) 以及 Rust stable。从主仓根目录执行，选择尚不存在的目录和 ZIP 文件名：

```powershell
$ErrorActionPreference = 'Stop'
$stage = 'build/studio'
$zip = 'build/PeanutStudio-local-win64.zip'
$unpacked = 'build/studio-check'
$sha = git rev-parse HEAD
if ($LASTEXITCODE) { throw 'Cannot read HEAD' }
./scripts/Package-Studio.ps1 -Destination $stage
$result = ./scripts/New-StudioArchive.ps1 -Directory $stage -ExpectedCommit $sha -Destination $zip
$result
Expand-Archive -LiteralPath $result.Archive -DestinationPath $unpacked
./scripts/Test-StudioPackage.ps1 -Directory $unpacked -ExpectedCommit $sha
```

`New-StudioArchive.ps1` 只接受与 `-ExpectedCommit` 匹配的干净构建。它在目标文件旁建立临时目录，压缩后解压复验，并核对解压前后的 `SHA256SUMS`。通过后才移到目标文件名，返回 `Archive`（绝对路径）和 `SHA256`。目标必须是包目录外的新 `.zip` 文件。最后两行将成品解压到独立位置供运行检查。Release 构建会用实际包运行 `test/studio/ReleaseArchiveTests.ps1`，覆盖重复目标、包内写入、错误提交、额外文件和内容损坏。

- 打包脚本会重新配置 Release，显式选择 `--rt_rgbe=cpp` 和 `--rt_light_sampling=independent`，避免沿用本地的实验解码器或分层光源采样，然后强制重建编辑器、CLI 和旧示例。资产编译器和 CPUI 前端分别使用各自的 `Cargo.lock`。脚本核对编译数据库中的 `PN_CUDA`、`PN_OPTIX` 和 Release 标志，并以 `--rt_sphere_simd=detect` 构建球体示例。包内 `pn_sphere_zig` 记录是否编入 Zig 内核（`PN_SPHERE_ZIG`），不代表运行时已启用。只有 CPU 同时支持 AVX2 和 FMA 时才调用该内核。
- 构建前后任一次主仓或子模块工作树有变更，包就标为 `source_dirty=True`。若只检查本地暂存目录，`Test-StudioPackage.ps1` 可省略 `-ExpectedCommit`；生成发行 ZIP 时必须同时匹配完整提交 SHA 和干净状态。构建期间 HEAD 改变会中止打包。
- 脚本从四个 EXE 出发，递归读取 `dumpbin /DEPENDENTS` 的普通和延迟加载依赖。只复制需要的可再发行 x64 运行库，未分类的导入会中止。系统 DLL、Vulkan 加载器、NVIDIA 驱动和 SDK 头文件不随包发布。PE 导入表不保证覆盖运行时动态加载的所有模块，仍要在没有开发工具路径的目录实测。
- 在仓库外用解压包打开 GLB 和 HDR，再打开搬迁后的 `.peanut`。从另一个空目录运行包内 CLI，检查 PNG、EXR 和 `--linear-digest`。两端对照以相同设备和参数的未降噪线性 RGB 为准，不用窗口截图替代。启动、重开、失败保护和旧示例都应单独检查。

## 发布条件

构建与发布是两个工作流。通过本地打包或 CI 构建不代表已经允许公开分发。

1. [构建](../.github/workflows/build.yml)使用 [setup-deps](../.github/actions/setup-deps/action.yml) 安装校验过的 CUDA 13.5.0 组件、Vulkan SDK 1.4.370.0 和固定提交的 [OptiX 9.1 头文件](https://github.com/NVIDIA/optix-dev/tree/f1f6dd803f3159992d248178f6e09421c6eb8b6d)。Release 等待 Debug、两种配置的单测与工程检查、CPU Golden 全部成功。常规 CI 不替代 RTX 实机验收。
2. 仅在精确的 `refs/heads/master` 上，由推送或手动构建触发，且仓库变量 `PEANUT_DISTRIBUTION_APPROVED` 的值严格等于小写 `true` 时，才上传 `PeanutStudio-Release`。缺省不上传。来自分叉仓库的 PR 可以[读取基准分支缓存](https://docs.github.com/en/actions/reference/workflows-and-actions/dependency-caching)。因此，构建任务直接从上游获取 CUDA、Vulkan SDK 和 OptiX 头文件，不把这些文件放进 Actions 共享缓存。
3. [发布](../.github/workflows/release.yml)自动接收成功的 `master` 推送构建。手动重试前检查当前 `master` 的提交、已有标签、发行记录和未过期的 `PeanutStudio-Release` 制品。若自动翻译已推进 `master`，或原构建未获上传批准，须先在获批后为当前提交手动运行构建。再选择 `master`，在 `build-run-id` 填入与该提交一致的成功构建 ID。下载前会检查构建是否恰好有一份非空、未过期的同名制品。部署失败不改变来源构建的结论。检出前从 GitHub 核对工作流路径、来源仓库、分支、事件、提交和成功状态。
4. 发布任务共用 `peanut-studio-release` 并发组。若该提交已有 `vYY.MM.DD.N` 标签则中止，避免重复发版。校验包来自干净提交后，压缩并解压复验，再预留 `vYY.MM.DD.N` 标签并上传 ZIP。标签冲突或上传失败会中止，不移动已有标签。若失败发生在标签创建后，先检查远端标签和可能残留的草稿，重试不会覆盖它们。

在已获取完整标签的仓库里，可用 `./scripts/Get-StudioVersion.ps1 -Commit (git rev-parse HEAD)` 预览版本。脚本只读本地标签，以 UTC 日期和当天最大十进制序号加一生成版本，首个序号为 1。它不预留标签；若本地标签不全，预览可能不同于发布结果。`test/studio/ReleaseVersionTests.ps1` 覆盖跨日、数字排序、重复提交、区域设置、Git 错误和溢出。

## 分发前的许可核对

源码、示例和 Windows 程序包分别核对。源码发布保留根目录 [MIT 许可](../LICENSE) 中的项目与 Walnut App Template 署名，不包含预编译的可执行文件、运行库、驱动或 SDK。构建者应从官方渠道取得开发工具和 SDK，并遵守各自的许可。相机示例 ZIP 只含 `camera-wide.peanut`、`camera-pair.peanut`、两组模型和 HDR，以及示例自己的 `LICENSE`。模型和编织纹理由 Blender 脚本生成，环境贴图来自[测试场景生成器](../test/fixtures/instanced-scene/generate.py)。发布示例时保留目录结构和许可，单独公布 ZIP 的 SHA-256。

发布 Windows 二进制包前，维护者须核对以下事项。包内的 [第三方声明](third-party-notices.txt) 记录组件和许可来源，不代替接收方协议。

- **Microsoft Visual C++**：确认构建和分发所用的许可适用于本项目。安装 [Build Tools](https://visualstudio.microsoft.com/license-terms/vs2026-ga-diagnostic-buildtools/) 本身不证明有权分发。只随应用提供 [Visual Studio 2026 可再发行清单](https://learn.microsoft.com/en-us/visualstudio/releases/2026/redistribution) 允许的未修改 Release 运行库，不分发调试库、预览版文件或编译器。按适用的 [Community](https://visualstudio.microsoft.com/license-terms/vs2026-ga-community/) 或 [Professional / Enterprise](https://visualstudio.microsoft.com/license-terms/vs2026-ga-pro-enterprise/) 许可中 **Distributable Code** 一节，应用须提供实质性的主要功能，分销商和外部用户须同意保护程度不低于原许可的条款。还须核对抗辩和赔偿责任，包括仅由可再发行代码引起的索赔例外。
- **CUDA**：按 [CUDA 13.5 许可 §1.1.2 和补充条款附件 A](https://docs.nvidia.com/cuda/archive/13.5.0/eula/index.html) 核对实际链接和复制的组件，包括静态运行库。应用须提供实质性附加功能，分发的 SDK 组件只供该应用使用。分发条款须保护 NVIDIA 的知识产权，维护者须保护用户的隐私、安全和合法权益。若分发修改过的 NVIDIA 示例源码或其衍生作品，按 §1.1.2 保留指定声明。
- **OptiX**：区分采用 BSD-3-Clause 的桩代码和受 [OptiX 9.1 协议](https://github.com/NVIDIA/optix-dev/blob/f1f6dd803f3159992d248178f6e09421c6eb8b6d/LICENSE.txt) 约束的部分。对后者，按 §1.1(ii) 只以二进制形式随应用分发，限在受支持的硬件上使用。与接收方订立可执行的协议，涵盖授权范围、使用限制、保密和 NVIDIA 知识产权。按 §1.5，在商业应用中使用相关 DesignWorks 软件前须[通知 NVIDIA](https://developer.nvidia.com/sw-notification)。
- **违规处置**：执行相关分发协议。发现或怀疑 CUDA 或 OptiX 的使用或分发违反适用条款时，按相应协议书面通知 NVIDIA。
- **随包文件**：核对 Peanut、GLFW、GLM、stb、OptiX 桩代码和两个 Rust 包的依赖许可。`licenses/` 中保留各版 CPUI、渲染器和图标包的 `LICENSE` 和 `NOTICE`。四个 AccessKit 包的 Apache 2.0 许可取自[上游工作区](licenses/AccessKit-APACHE.txt)，升级时核对其版本与许可。

未确认二进制分发条件时，保持 `PEANUT_DISTRIBUTION_APPROVED` 未设置或关闭。可独立发布源码和已获授权的示例，发行说明应明确列出实际附件。若仅批准单次二进制发行，完成后恢复原设置；长期保留 `true` 会让后续符合条件的 `master` 推送自动发布。
