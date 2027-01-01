# peanut-scene-dsl：用 Haskell 生成测试场景

这个独立的 Cabal 包把球体、方形面片、材质和变换组合成场景，输出单文件二进制 glTF 2.0（`.glb`）。文件可以直接拖入 Studio，也可以交给 [peanut-assets](../peanut-assets/README.md) 编译。生成器不写 `.rayscene`、依赖清单或 `.peanut`，不参与 Studio 和 CLI 的默认构建。

## 生成第一个场景

在 `tools/peanut-scene-dsl` 下运行。需要 GHC 和 Cabal；库和程序只用 `base`、`bytestring`、`containers`、`directory`、`filepath`。这些包已随 GHC 安装时可以离线构建。

```powershell
cabal build all --offline
cabal test --offline
$gen = cabal list-bin exe:peanut-scene-dsl
& $gen material-grid metals.glb
& $gen sphere-grid shared.glb 32
& $gen light-grid panels.glb 8
```

只有 GHC 时，也可以在同一目录运行 `runghc -isrc app/Main.hs area-light light.glb`。每次选择一个新文件名，父目录须已存在。不要并发写同一路径。

| 预设 | 内容与检查目标 |
| --- | --- |
| `material-grid` | 5×5 个球。从左下角逐行排列，向右金属度增加，向上粗糙度增加，取值均为 0、0.25、0.5、0.75、1。 |
| `area-light` | 正面朝 +Z 的漫反射面、朝 −Z 的暖色发光面，以及两者间的遮挡球。用黑色环境可隔离面光源。 |
| `instancing` | 左、中两个球引用同一网格，右侧铜色球复用几何数据，但引用另一份材质。 |
| `light-grid` | 一块朝 +Z、边长为 SIDE 的漫反射接收面，另有 SIDE² 块朝 −Z、边长 0.25 的暖色发光面。灯位于 z=1.5，中心间距为 1。默认 SIDE=10，范围 1–128。 |
| `sphere-grid` | 单个网格和材质的实例阵列。可在文件名后给出每边数量，默认 10，范围 1–128。 |

所有球均为八面体细分三次得到的三角网格，不是旧球体示例的解析球。glTF 按图元绑定材质，因此不同材质需要不同 mesh，但可以共用位置、法线和索引。这里不模拟 Studio 的实例编辑覆盖；导入 `instancing` 后可在编辑器中修改其中一个实例检查隔离性。

## 组合自己的场景

[Peanut.Scene](src/Peanut/Scene.hs) 提供 `sphere`（半径）、`panel`（边长）、`translate`（相对平移）和按顺序组合的 `<>`。颜色为线性 RGB，不能直接把显示字节当作颜色。以下表达式可在 `cabal repl lib:peanut-scene-dsl` 中使用：

```haskell
import Peanut.Scene
import Peanut.Geometry (Vec3(..))
import Peanut.Export.Gltf (encodeGlb)
let matte = Material (LinearRGB 0.7 0.2 0.1) 0 0.8 (LinearRGB 0 0 0)
let pair = sphere 0.4 matte <> translate (Vec3 1 0 0) (sphere 0.4 matte)
validate pair
```

`validate` 检查空场景、实例数量、有限坐标、正尺寸，以及限制在 `[0,1]` 的颜色、发光、金属度和粗糙度。`encodeGlb pair` 先校验，再返回 `Either String ByteString`（惰性字节串）。导出器按形状共享几何、按形状和材质共享网格，保留节点顺序。最终资产限制由 Rust 导入器执行。更多例子见 [Peanut.Presets](src/Peanut/Presets.hs)。

## 跨工具验证

[Scene DSL 工作流](../../.github/workflows/scene-dsl.yml)在 Ubuntu 上运行 Cabal 构建和测试、Ormolu 格式检查、HLint，以及下方不带 RTX CLI 的 CPU 集成测试。修改 DSL、资产编译器或工作流时触发，也可定期或手动运行。不需要 Xmake、CUDA 或 GPU。

在本目录中，使用上面的 `$gen` 和仓库已有的 Rust、RTX 构建产物。Python 脚本只用标准库。第一条测试不需要 GPU；第二条额外要求可运行的 RTX CLI 和它旁边的 `Probe.ptx`。

```powershell
$assets = '../peanut-assets/target/release/peanut-assets.exe'
$cli = '../../build/windows/x64/release/peanut.exe'
python -B test/integration.py $gen $assets
python -B test/integration.py $gen $assets $cli
```

脚本在临时目录检查场景结构、重复输出、参数边界、已有文件保护、两版渲染快照和依赖清单。指定 CLI 后，用 25 条射线核对实际命中的金属度与粗糙度。需要手动渲染时，先运行 `& $assets compile metals.glb metals.rayscene`，再按[离线渲染说明](../../docs/rtx-diagnostics.md#离线渲染)指定 HDR 环境。

## 本地只读检查

将 Ormolu、HLint 和 Ruff 加入 `PATH`，从仓库根目录运行以下命令。无需安装 Git 钩子；命令只检查，不改写文件。

```text
prek run ormolu --all-files
prek run hlint --all-files
prek run ruff --files tools/peanut-scene-dsl/test/integration.py
prek run ruff-format --files tools/peanut-scene-dsl/test/integration.py
```

编辑器以本目录为 Cabal 项目根，使用与 GHC 匹配的 Haskell Language Server。
