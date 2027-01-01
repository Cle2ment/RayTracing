# 渲染与资产验证

## 本地质量检查

跨提交比较和原始数据格式见[性能对照](../docs/performance.md)。

在仓库根目录用 `prek run --all-files` 执行只读检查，或用 `prek run --files <文件...>` 限定文件。无需安装 Git 钩子。`.pre-commit-config.yaml` 直接调用本机的 clang-format、Zig、Cargo rustfmt、StyLua、Ormolu、HLint 和 Ruff。Rust 按整个 crate 检查。[quality.yml](../.github/workflows/quality.yml) 每次推送都检查格式、Python 类型和翻译脚本；[verification.yml](../.github/workflows/verification.yml) 负责静态分析、动态检查与跨语言差分。纯文档改动跳过原生构建和差分。每周一及手动触发时，各工作流不按路径过滤。

[Windows 构建](../.github/workflows/build.yml) 只缓存公开的 xrepo 依赖、Cargo 下载和经过 SHA-256 校验的 Zig 压缩包，不缓存开发者 SDK 或发行目录。Linux 验证复用 Cargo 下载和 Lake 缓存。缓存命中不跳过测试、Zig 校验或发行检查。

`verification/history.cpp` 用独立的线性时间轴对照编辑器的撤销和重做栈。每步检查选择状态、保存修订、分组取消、分支截断和场景变更标记。默认入口运行 64 组、每组 1024 步；定义 `PEANUT_FUZZ_HISTORY` 后同一模型接收 libFuzzer 的操作序列。Linux CI 对历史和 HDR 测试启用 ASan、UBSan，并限定每次模糊测试为 10,000 次。复现失败时，把产生的输入文件作为参数传给同一模糊测试程序。

## RGBE 行布局

```powershell
zig test src/rtx/Rgbe.zig -O Debug --cache-dir build/rgbe-test
python -B scripts/verify_rgbe.py
```

第二条命令需要 Lean 和接受 GCC 参数的 C++20 编译器，不依赖 Zig。在 Windows x64 上可加 `--zig-object <对象文件>` 和 `--asm-object <对象文件>`，同时检查与宿主链接器兼容的 Zig 和汇编实现。`Rgbe.lean` 证明四平面索引有界且互不重叠、合法行的字节数可用 32 位表示，以及 24 字节纹素内的 RGB 写入与采样字段隔离。`RgbeAudit.lean` 检查定理类型与传递公理依赖。

`rgbe.cpp` 每次只改一个输入字节，将生产解码器实际改变的输出偏移与 Lean 对照。测试包含错误平面负控、非法宽度和坐标。证明不覆盖文件解析、浮点舍入或机器指令；尾数、指数、随机行宽和输出护栏由 `peanut-environment-check` 另行验证。[CPU 载入基线](../docs/rtx-diagnostics.md#cpu-载入基线)说明如何比较性能。

## 像素索引

从仓库根目录运行。验证需要 Python 3.9+、Elan 和能接受 GCC 参数的 C++17 编译器。
`lean-toolchain` 锁定 Lean 版本。渲染器的构建、运行和发行不依赖 Lean。

```powershell
# 无需 GPU、CUDA、OptiX 或 Peanut 子模块
python -B scripts/verify_pixel_index.py

# 在已有 CUDA / OptiX 开发环境的 Windows 机器上增加实机对照
xmake build peanut-cli
python -B scripts/verify_pixel_index.py --gpu build/windows/x64/release/peanut.exe
python -B scripts/test_optix.py build/windows/x64/release/peanut.exe
```

只检查证明时，在本目录执行 `lake --wfail build`。CI 运行第一条 Python 命令；
没有传 `--gpu` 时，跳过实机检查，不算 GPU 验收成功。

## 规格和信任边界

宽高为正，射线数等于 `width * height` 且不超过 `2^32 - 1`，启动深度为 1。
约定 OptiX 返回 `0 ≤ x < width`、`0 ≤ y < height`，设备的 `unsigned` 为 32 位。
主机在 `ValidLaunch` 中先拓宽再相乘；设备端 `PixelIndex` 依赖这些前提，不逐像素检查。

| 检查 | 能说明什么 |
| --- | --- |
| `Pixel.bounded` | 自然数偏移 `y * width + x` 小于像素总数。 |
| `Pixel.injective` | 同一行宽下，不同合法坐标不会写到同一位置。 |
| `Pixel.exact32` | `UInt32` 乘法和加法各自转换回自然数后都精确，因而上述两条适用于机器字模型。 |
| `Audit.lean` | 独立声明验收类型，固定检查器的输入判定和返回公式，逐项审计 `PixelIndex` 模块的传递公理依赖，仅允许 `propext`。 |
| `pixel_index.cpp` | 编译实际生产头文件，抽样对照 Lean 可执行模型。`3×2` 的 `(0,1)` 必须返回 3，用高度作步长会返回 2。 |
| `--probe --indices WIDTH HEIGHT` | 读取正常探针输入，在实际 raygen 中把生产索引写到独立槽 `x * height + y`，按列输出。此模式不求交；原探针单独检查求交。 |

`Main.lean` 每行读 `width height count x y`，输出索引或 `invalid`。极限尺寸仅做算术对照，
不分配巨型缓冲区。原探针每次最多接收 65536 条射线；算术上合法不代表设备能启动或分配。

审查时先核对验收类型和前提，再看证明。不得以 `sorry`、`admit`、新增公理或弱化规格消除失败。
改动 `Audit.lean`、工具链、CI、观测顺序或对照数据时须独立复核。信任 Lean 内核和上述公理；
编译器、驱动、硬件及测试程序不在证明范围内。差分测试不能证明所有 C++ / PTX 实现都满足模型。

## 球体和面光源网格跨语言差分

按 [Scene DSL](../tools/peanut-scene-dsl/README.md) 构建生成器和 Rust 资产编译器。回到仓库根目录，在已安装 Lake 和支持 C++20 的 `g++` 的环境中运行：

```powershell
uv run --no-project python -B scripts/verify_scene_dsl.py $gen $assets
```

`$gen`、`$assets` 须为可执行文件的绝对路径。脚本构建并审计 [SceneDsl](SceneDsl.lean)，让 Haskell 分别生成 `sphere-grid` 和 `light-grid` GLB，经 Rust 编译后由 C++ 的 `rt::LoadScene` 读取。逐行核对实例 ID、网格和材质引用、二倍平移坐标。负控把第一个网格元素移到第二个元素的位置，灯阵列的接收面保持原位；即使两层读取器都接受该文件，差分也必须检出。另测越界和非整数边长。

Lean 证明边长 1–128 对应 1–16384 个网格元素、坐标界限与奇偶性、镜像对称和行优先索引的一一对应。光源场景还包括 ID 为 1 的接收面，灯从 ID 2 开始，总实例数为 2–16385。灯的高度在模型中以两倍坐标 3 表示。差分检查布局和引用，不检查法线、辐射强度或成像质量。[公理审计](SceneDslAudit.lean) 仅允许 `propext`。证明不覆盖 GLB 编解码、浮点运算或渲染，实际实现由差分抽查。

## 资产索引与场景不变量

从仓库根目录运行（需要 Rust Stable，无需 GPU）：

```powershell
lake -d verification --wfail build
cargo +stable run --locked --manifest-path tools/peanut-assets/Cargo.toml --example verify-indices
cargo +stable test --locked --manifest-path tools/peanut-assets/Cargo.toml
```

- **图元索引重定位**：`Assets.rebase` 要求整个图元区间能用 32 位计数表示，且局部索引小于顶点数。
  证明返回值在区间内、两次加法都精确、分离区间不产生相同索引。
  若整个区间位于顶点表内，返回值可构造为该表的有界索引 `Fin vertices.length`。
  `AssetMain.lean` 逐行读取 `base count local`。Rust 示例直接调用导入器的 `rebase`，
  并以第二个图元漏加基址为负例。材质和纹理等引用由导入器校验和测试覆盖。
- **层级和实例身份**：给定每条父子边深度严格增加的证书，可推出无环；从非零且大于旧 ID 的值
  单调分配新 ID 不冲突。还验证了祖先路径函数组合的顺序，以及构建失败不替换旧文档。
  Rust 使用根遍历计数、检查过的整数加法和候选快照；数学模型不等于对这些实现或浮点误差的证明。
- `AssetAudit.lean` 固定验收类型，对 `Assets` 的全部声明执行与像素证明相同的公理白名单检查。
  具体支持范围见[资产检查工具](../tools/peanut-assets/README.md)。

## 光照积分与采样

从仓库根目录运行：

```powershell
python -B scripts/verify_transport.py
uv run --frozen --project scripts/golden python -B scripts/test_path_tracing.py tools/peanut-assets/target/release/peanut-assets.exe build/windows/x64/release/peanut.exe
```

第一条只需要 Lean、Python 和兼容 GCC 的 C++17 编译器。第二条需要已构建的资产工具与 RTX 可执行文件。
[三角灯与 GGX 独立积分](../docs/rtx-diagnostics.md#回归)不需要 GPU。

- 精确模型以自然数表示非负有理数的分子、分母，不把整数除法当作实数除法。对样本列表验证分批求和与计数；
  对不同时为零的采样密度验证平方权重归一；在存活概率大于零且不超过 1 时验证单次存活补偿的期望；
  验证合法输入下 Schlick 反射率的范围，以及给定正的面积到立体角雅可比时，转换后可恢复原密度。
  这里不证明几何雅可比公式本身。验收类型与公理检查见 `TransportAudit.lean`。
- 差分输入为 `a b p q f m`。比较两项 MIS 权重、存活概率为 `p/q` 时的补偿值、
  基础反射率为 `f/q`、余弦为 `m/q` 时的 Schlick 值及前两项、全部六项的平均值。前两类使用双精度，相对误差上限
  2e-15；Schlick 使用单精度，绝对误差上限 5e-7；平均值转单精度，相对误差上限 6e-8。
  负控分别替换成一次权重、漏补偿、线性插值、错误样本数和固定除以六。
- RTX 用正视粗糙白色非金属平面，积分其上方单位距离、边长 2 的发光方形。对 8 个固定种子
  （1–8）分别取 256、16,384 SPP，比对红通道与 128×128 象限中点求积结果。
  高采样时要求 RMSE 下降且不超过 0.01，平均有符号误差绝对值不超过 0.005。

这些证明不覆盖实际浮点舍入、完整 GGX 的能量守恒、随机源独立性或驱动。
有限反弹上限会截断光路；单个场景通过误差阈值不表示整个渲染器无偏。

## CUDA/Vulkan 显示交接

在仓库根目录执行 `python -B scripts/verify_interop.py`。需要 Lean 和支持 C++20 的 `g++`，不需要 GPU。
`Interop.lean` 对单个共享缓冲区建模；`InteropAudit.lean` 独立检查转移表和定理类型，传递公理只允许 `propext`。

1. Vulkan 释放缓冲区并发出 free。确认提交完成后，CUDA 才能排队等待 free、写入并发出 ready。
2. CUDA 同步成功后，Vulkan 才能等待 ready、取得所有权、复制和再次释放。仅发出信号不等于确认完成。
3. 写入中途放弃时，必须确认 CUDA 已排空才能退役。拒绝的转移不推进状态；销毁后不接受任何事件。
4. 帧门独立比较文档身份和修订号。任一不同都拒绝发布，包括换文档但修订号相同的情况。

`InteropMain.lean` 和 `interop.cpp` 接收状态、事件及两对版本号，输出下一状态（8 代表拒绝）和帧门结果。
9 个状态码 × 9 个事件码 × 8 组版本构成 648 个对照，含无效编码和 64 位边界。
5 个负控分别模拟漏等 fence、漏同步、过早销毁、跨文档发布及修订号截断。

模型把成功的等待和排空作为前提，不证明驱动、设备丢失后的清理、双槽调度或文档回滚。
这些实现边界需要另做[实机检查](../docs/editor.md#rtx-显示与窗口)。

## 工程身份与持久化

从主仓根目录运行，需要 Python 3、Elan 和能接受 GCC 参数的 C++20 编译器。无需 GPU、CUDA、窗口系统或实际工程文件。

```powershell
python -B scripts/verify_project.py
```

[Project.lean](Project.lean) 对照生产 [ProjectProtocol.h](../src/project/ProjectProtocol.h) 的版本、身份准入和编解码。传入的 `resourcesMatch` 表示调用方已经核对了资源，模型不自行计算文件摘要。

1. `accept_iff` 把可执行检查与身份约束联系起来。原始实例非空，ID 非零且唯一，来源为自己，父级不能是自己。保存后原始实例仍按原顺序构成前缀；新增实例同父、来源指向原件，不能把副本当作新的来源。
2. `record_length` 和 `decode_encode` 说明 `(id, source, parent)` 的编码恰为 24 字节，三个字段均在 64 位范围内时，小端解码还原原值。`persistence_round_trip` 将这条性质用于通过准入检查的身份列表。
3. `restore_parse_failure` 和 `restore_rejected` 说明解析失败或准入失败时，模型保留旧列表。它们不证明文件系统原子性或实际 GUI 已完成显示提交。

[ProjectAudit.lean](ProjectAudit.lean) 核对定理类型和传递公理，白名单仅含 `propext`。脚本构建 `ProjectAudit`、`ProjectMain`，再用同一批输入驱动 Lean 和 [C++ 对照程序](project.cpp)。独立的 Python 期望值覆盖 29 个接受、48 个拒绝和 264 个编解码用例。编码和解码分开喂入字节，避免两个相反的字节序错误相互抵消。

模型不覆盖全部[工程格式](../docs/studio-project.md)、相机和材质、文件锁或驱动。路径、摘要和冲突由 `peanut-project-check` 检查，重载、显示失败和跨端线性像素由[编辑器实机回归](../docs/editor.md#回归检查)检查。
