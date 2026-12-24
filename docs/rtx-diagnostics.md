# RTX 场景求交和诊断图

从仓库根目录运行。需要 Windows x64、CUDA、OptiX SDK 9.1、支持 OptiX 的 NVIDIA 驱动和 Rust Stable。
`peanut.exe` 从自身目录读取 `Probe.ptx`。下面的示例使用 Release 配置。

```powershell
xmake f -m release --rt_cuda=on -y
xmake build peanut-cli
xmake build peanut-assets

$assets = "tools/peanut-assets/target/release/peanut-assets.exe"
$peanut = "build/windows/x64/release/peanut.exe"
$run = "build/diagnostics-" + (Get-Date -Format yyyyMMdd-HHmmss)
python -B test/fixtures/p0/generate.py $run
& $assets compile "$run/double_instance.glb" "$run/double.rayscene"
& $peanut diagnose "$run/double.rayscene" "$run/images" 960 800
```

把输入换成自己的静态 glTF 或 GLB 即可检查模型。支持范围见[资产工具](../tools/peanut-assets/README.md)，
二进制数据定义见[场景包](scene-packet.md)。编译目标和图片目录都要使用新路径。若写盘中途失败，
请丢弃该次不完整输出。命令返回非零代表失败，不会静默切换到旧球体渲染器。

## 逐射线查询

```powershell
@'
3
0.25 0.25 2  0 0 -1
4.5  2.75 2  0 0 -1
-2   0    2  0 0 -1
'@ | & $peanut trace "$run/double.rayscene"
```

首项是射线数量（1 到 65,536），每条射线为世界空间原点和非零方向。每行 JSON 返回一个结果。
示例依次命中对象 1、对象 3、未命中；两次命中的 `t` 分别为 2 和 4。`t` 仅在方向为单位向量时是距离。
`instanceId` 是快照内从零开始的稠密序号，`objectId` 是文档的 64 位 ID。`primitiveIndex` 是网格内
三角形序号，`slot` 是 glTF 图元序号，`material` 是应用覆盖后的材质下标。没有显式材质或 UV 时返回 `null`。

查看标准错误中的设备名和 `GAS=1 IAS=2`。这里的 `IAS` 数值是单个 IAS 内的实例数。
未实例化的网格不构建 GAS，多个对象引用同一网格时只构建一次。

## 八种输出

`peanut diagnose FILE.rayscene NEW_DIR WIDTH HEIGHT [CAMERA_ID]`

默认沿 −Z 正交观察，按变换后的网格包围盒自动取景。可在末尾指定相机对象 ID（源节点号加一），
使用对应透视或正交投影，按相机近远面裁剪。若相机指定宽高比，请选相匹配的输出尺寸。
单边最多 8192，总计最多 16,777,216 像素。采样点为像素中心，坐标原点在左上。

| 输出 | 读图方式 |
| --- | --- |
| `geometric.png` | 按世界空间三角形绕序计算的法线，分量从 `[-1,1]` 映射到 `[0,255]`。镜像会反转绕序。 |
| `normal.png` | 顶点法线按重心插值、逆转置变换并归一化。没有法线或插值为零时用几何法线。 |
| `uv.png` | 红绿分别为 U、V，显示时截到 `[0,1]`。缺 UV 为黑。 |
| `depth.png` | 视轴深度，近处 255、远处 1，同深度时为 255。具体范围见终端。 |
| `material.png` | 材质下标着色，缺省材质为白。 |
| `instance.png` | 按 `instanceId` 着色。两种 ID 图都取 `(下标 + 1) × 0x9e3779` 的低 24 位，按 RGB 排列。 |
| `albedo.png` | 基色纹理按环绕方式做最近邻读取，sRGB 解码后乘线性基色因子，再编码到 sRGB。 |
| `barycentric.png` | RGB 对应三角形顶点顺序的三个重心权重。 |

未命中像素为黑色。求交在 RTX 上进行，命中属性插值、诊断采样和 PNG 编码在 CPU 上执行。
此模式不计算光照、透明遮罩、法线贴图、抗锯齿或降噪，不是最终 PBR 渲染。

## 用 GPU 检查材质和可见性

`trace` 和 `diagnose` 保留原始几何命中，适合检查被遮罩剔除的三角形。要看材质实际保留的表面，
把 `trace` 换成 `sample`，或把 `diagnose` 换成 `materials`。输入格式、相机和输出目录规则不变。

```powershell
@'
2
0.625 0.125 2  0 0 -1
3.75  2.375 2  0 0 -1
'@ | & $peanut sample "$run/double.rayscene"
& $peanut materials "$run/double.rayscene" "$run/materials" 960 800
```

两条射线命中同一纹理的红色区域。`normal` 是应用法线贴图后的世界空间法线，
镜像实例的 X 分量与原实例相反；`shadingNormal` 仍为贴图前的参考值。
`sample` 还返回线性 RGB 的 `baseColor`、`emissive` 和标量 `alpha`、`metallic`、`roughness`、`occlusion`。

`materials` 按同一可见性规则输出 11 张图。原八张图中的 `normal.png` 包含法线贴图，
`albedo.png` 来自 GPU 采样。新增三张：

| 输出 | 读图方式 |
| --- | --- |
| `orm.png` | 红、绿、蓝分别为遮蔽、粗糙度、金属度，直接映射到 8 位，无 sRGB 转换。 |
| `emissive.png` | 自发光颜色与纹理相乘后编码到 sRGB，不计算对其他表面的照明。 |
| `alpha.png` | 可见表面的 alpha，`OPAQUE` 固定为白。遮罩孔洞显示后方表面的值，未命中为黑。 |

GPU 使用原尺寸 RGBA8 或 RGBA16 纹理，按每个绑定的环绕方式和放大过滤器读取第 0 级。
指定最近邻时取单个纹素，其余情况用双线性插值。基色和自发光的 RGB 在插值前解码为线性值，
其他通道按线性数据读取。缺少切线时从三角形边和 UV 推导切线基。
缺少顶点法线时使用面法线，忽略模型附带的切线，重新推导切线基。

单面材质拒绝背面；双面材质的背面翻转着色法线。`MASK` 在求交过程中忽略低于阈值的候选点，
继续查找后方表面，等于阈值的点保留。材质模式遇到 `BLEND` 时明确报错。
当前只验证材质输入和可见性，不计算光照、玻璃透射、混合透明或多级纹理过滤。

## 回归

```powershell
python -B scripts/test_scene_trace.py $assets $peanut
uv run --frozen --project scripts/golden python -B scripts/test_diagnostics.py $assets $peanut
uv run --frozen --project scripts/golden python -B scripts/test_gpu_materials.py $assets $peanut
python -B scripts/test_optix.py $peanut
python -B scripts/verify_pixel_index.py --gpu $peanut
```

第一项还构造一份含三份网格的场景，检查三个实例只引用两份 GAS。第二项读取实际 PNG，
核对双实例、镜像法线、颜色、材质、深度、投影和裁剪。第三项用已知射线检查五个纹理槽、遮罩、双面、镜像和实例覆盖。
最后两项验证旧探针与像素索引。
