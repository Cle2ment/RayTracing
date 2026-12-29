# Peanut Studio 的 Windows 发行包

## 运行与校验

完整解压 Windows x64 包，启动 `peanut-editor.exe`。运行需要 NVIDIA RTX、兼容 CUDA 13.5 和 OptiX 9.1 的驱动，以及支持 Vulkan 1.3 动态渲染和 synchronization2 的运行时。不要求安装开发 SDK、Xmake、Rust 或 Python。

| 文件 | 用途 |
| --- | --- |
| `peanut-editor.exe` | 默认的 [Studio 编辑器](editor.md) |
| `peanut.exe` | [离线渲染与诊断](rtx-diagnostics.md) |
| `peanut-assets.exe` | 导入 GLB、glTF，重开引用它们的工程 |
| `Probe.ptx` | Studio 和 CLI 共用的 OptiX 设备程序 |
| `RayTracing.exe` | 可选的旧球体示例，不是 RTX 失败后的备用入口 |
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
./scripts/Test-StudioPackage.ps1 -Directory $stage -ExpectedCommit $sha
Compress-Archive -Path "$stage/*" -DestinationPath $zip
Expand-Archive -LiteralPath $zip -DestinationPath $unpacked
./scripts/Test-StudioPackage.ps1 -Directory $unpacked -ExpectedCommit $sha
Get-FileHash -LiteralPath $zip
```

- 打包脚本会重新配置 Release 并强制重建编辑器、CLI 和旧示例。资产编译器使用 `Cargo.lock`。脚本核对编译数据库中的 `PN_CUDA`、`PN_OPTIX` 和 Release 标志，记录旧示例是否编入 `PN_ISPC`。只有运行机器支持 AVX2 时才调用该 SIMD 路径。
- 构建前后任一次工作树有变更，包就标为 `source_dirty=True`。本地试包可省略 `-ExpectedCommit`；指定后必须同时匹配完整提交 SHA 和干净状态。构建期间 HEAD 改变会中止打包。
- 脚本从四个 EXE 出发，递归读取 `dumpbin /DEPENDENTS` 的普通和延迟加载依赖。只复制需要的可再发行 x64 运行库，未分类的导入会中止。系统 DLL、Vulkan 加载器、NVIDIA 驱动和 SDK 头文件不随包发布。PE 导入表不保证覆盖运行时动态加载的所有模块，仍要在没有开发工具路径的目录实测。
- 在仓库外用解压包打开 GLB 和 HDR，再打开搬迁后的 `.peanut`。从另一个空目录运行包内 CLI，检查 PNG、EXR 和 `--linear-digest`。两端对照以相同设备和参数的未降噪线性 RGB 为准，不用窗口截图替代。启动、重开、失败保护和旧示例都应单独检查。

## 发布条件

构建与发布是两个工作流。通过本地打包或 CI 构建不代表已经允许公开分发。

1. [构建](../.github/workflows/build.yml)使用 [setup-deps](../.github/actions/setup-deps/action.yml) 安装校验过的 CUDA 13.5.0 组件、Vulkan SDK 1.4.370.0 和固定提交的 [OptiX 9.1 头文件](https://github.com/NVIDIA/optix-dev/tree/f1f6dd803f3159992d248178f6e09421c6eb8b6d)。Release 等待 Debug、两种配置的单测与工程检查、CPU Golden 全部成功。常规 CI 不替代 RTX 实机验收。
2. 仅在精确的 `refs/heads/master` 上，由推送或手动构建触发，且仓库变量 `PEANUT_DISTRIBUTION_APPROVED` 的值严格等于小写 `true` 时，才上传 `PeanutStudio-Release`。缺省不上传。工具链缓存与可下载的发行包是两类不同的产物。
3. [发布](../.github/workflows/release.yml)自动接收成功的 `master` 推送构建。手动重试时选择 `master`，在 `build-run-id` 填写与当前提交相同的合格构建运行 ID。部署失败不改变来源构建的结论。检出前从 GitHub 核对工作流路径、来源仓库、分支、事件、提交和成功状态。
4. 发布任务共用 `peanut-studio-release` 并发组。下载后验证干净提交，压缩并解压复验，再预留 `vYY.MM.DD.N` 标签并上传 ZIP。标签冲突或上传失败会中止，不移动已有标签。若失败发生在标签创建后，先检查远端标签和可能残留的草稿，重试不会覆盖它们。

公开分发前，维护者须核对 [第三方声明](third-party-notices.txt)、随包许可证、Microsoft 运行库及 NVIDIA CUDA 和 [OptiX 条款](https://github.com/NVIDIA/optix-dev/blob/f1f6dd803f3159992d248178f6e09421c6eb8b6d/LICENSE.txt)，确认接收方适用的许可条款和传递义务已落实，再决定是否开启分发。仓库的 MIT 许可证不替代这些条款。
