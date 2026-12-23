# 渲染与资产验证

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

## 资产索引与场景不变量

从仓库根目录运行（需要 Rust Stable，无需 GPU）：

```powershell
lake -d verification --wfail build
cargo +stable run --locked --manifest-path tools/peanut-assets/Cargo.toml --example verify-indices
cargo +stable test --locked --manifest-path tools/peanut-assets/Cargo.toml
```

- FV2：`Assets.rebase` 要求整个图元区间能用 32 位计数表示，且局部索引小于顶点数。
  证明返回值在区间内、两次加法都精确、分离区间不产生相同索引。
  若整个区间位于顶点表内，返回值可构造为该表的有界索引 `Fin vertices.length`。
  `AssetMain.lean` 逐行读取 `base count local`。Rust 示例直接调用导入器的 `rebase`，
  并以第二个图元漏加基址为负例。材质和纹理等引用由导入器校验和测试覆盖。
- FV3：给定每条父子边深度严格增加的证书，可推出无环；从非零且大于旧 ID 的值
  单调分配新 ID 不冲突。还验证了祖先路径函数组合的顺序，以及构建失败不替换旧文档。
  Rust 使用根遍历计数、检查过的整数加法和候选快照；数学模型不等于对这些实现或浮点误差的证明。
- `AssetAudit.lean` 固定验收类型，对 `Assets` 的全部声明执行与像素证明相同的公理白名单检查。
  具体支持范围见[资产检查工具](../tools/peanut-assets/README.md)。
