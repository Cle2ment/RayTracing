# RTX 场景求交和诊断图

需要交互式导入、选取实例或检查显示路径时，见 [Peanut Studio](editor.md)。CLI 使用原始线性结果，不应用编辑器的显示降噪。

从仓库根目录运行。需要 Windows x64、CUDA、OptiX SDK 9.1、支持 OptiX 的 NVIDIA 驱动和 Rust Stable。
`peanut.exe` 从自身目录读取 `Probe.ptx`，打开引用 glTF 或 GLB 的工程还会调用同目录的 `peanut-assets.exe`。CLI 不需要窗口或 Vulkan 设备。下面使用 Release 配置。

```powershell
xmake f -m release --rt_cuda=on -y
xmake build peanut-cli

$assets = "build/windows/x64/release/peanut-assets.exe"
$peanut = "build/windows/x64/release/peanut.exe"
$run = "build/diagnostics-" + (Get-Date -Format yyyyMMdd-HHmmss)
python -B test/fixtures/instanced-scene/generate.py $run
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

## HDRI 直接漫反射

```powershell
& $peanut environment "$run/double.rayscene" "$run/environment.hdr" "$run/lit" 960 800 128 42
```

参数依次是场景包、环境图、新输出目录、宽、高、每像素环境采样数（1–65536）、随机种子
（0–4294967295），末尾可再指定相机对象 ID。取景和分辨率限制与 `diagnose` 相同。
每个像素从中心发出一条主射线，采样数只控制环境光照，不做边缘抗锯齿。
随机序列由种子和全图像素下标确定，分批提交不会重置序列。

- `linear.pfm`：线性 RGB 辐亮度，32 位小端浮点，按 PFM 约定从底行写到顶行。做数值对比请读此文件。
- `preview.png`：对各通道应用 `x / (1 + x)`，再编码为 sRGB。这张图仅供查看。

输入为经纬度展开的 Radiance RGBE `.hdr`，要求 `FORMAT=32-bit_rle_rgbe`、`-Y H +X W`，
支持未压缩数据和逐扫描线的通道 RLE，不支持旧式重复标记。按原始 RGBE 值解码，
不额外应用曝光或伽马元数据。文件最大 256 MiB，单边最多 16384，总计最多 16,777,216 个纹素。
+Y 为北极；赤道沿 +X、+Z、−X、−Z 依次对应 U = 0、0.25、0.5、0.75。
主射线未命中或超过远裁剪面时直接显示该方向的环境纹素。

光照积分把每个纹素视为常量。先按 Rec.709 亮度乘以纹素立体角构建别名表，
混入 1/1024 的均匀球面概率；全黑时改用均匀球面分布。选中纹素后，在它的方位角和极角余弦范围内
均匀采样。每个可见方向的贡献为入射辐亮度乘着色余弦，再除以每球面度的概率密度。
几何背半球和被遮挡方向贡献为零，阴影射线沿用 `MASK` 与单双面规则，不受相机裁剪面限制。

对所有样本取平均，乘 `baseColor × (1 − metallic) / π`，最后加上表面自发光。
无遮挡、法线一致的平面在常量环境 `L` 下应得到 `emissive + baseColor × (1 − metallic) × L`。
这里不叠乘 AO，不计算镜面反射、间接光或发光三角形对其他物体的照明。
因此在 `environment` 漫反射诊断图里，纯金属只显示自身发光。要看金属反射，请用 `render`。

## 多次反弹路径追踪

```powershell
& $peanut path "$run/double.rayscene" "$run/environment.hdr" "$run/path" 960 800 128 42 6
```

`path` 在 `environment` 的种子之后增加反弹上限（1–32），然后可选相机 ID。
末尾还可加 `--batch-spp=N`（1–512，默认 64）控制一次提交的每像素样本数，不改变总采样数。
同一设备和构建中，固定相同输入和种子，改变分批大小应得到相同线性结果。
有指定相机时，`path` 将实例平移到相机相对坐标；自动取景则先以首个实例为原点计算包围盒。
这能减少整体平移造成的精度损失，但不能恢复导入前已丢失的顶点或变换精度。
每个样本重新在像素内取点。GPU 在当前像素块内跨批保留双精度和，最终输出与 `environment`
格式相同的 `linear.pfm` 和 `preview.png`。累积不跨进程保存。

- `1` 表示在相机首次命中处散射一次，仍计算下一段命中的发光或环境。第 3 次散射后开始用
  Russian Roulette 终止路径，存活路径按存活概率补偿。相机的近远裁剪不限制后续光路。
- 每次散射分别对环境和发光三角形进行直接光采样（NEE）。每个候选三角形按世界面积、发光因子亮度
  和发光面数加权，并混入 1/1024 的均匀离散概率。贴图、实例覆盖和透明遮罩决定采样点实际发光量。
  同一网格的不同实例分别计入；超过 1,048,576 个候选发光三角形时报错。
- 光源采样和材质采样以立体角为共同度量，使用平方权重的多重重要性采样（MIS）。
  命中三角形时只与该三角形的采样密度比较，逃逸时只与环境密度比较，相机直接看到的发光不降权。
- 材质混合 GGX 可见法线采样和余弦漫反射。金属度控制基础反射率和漫反射占比。
  粗糙度下限为 0.05，零粗糙度也按有限宽度高光计算。当前不支持理想镜面、玻璃透射、体积或 `BLEND`。

`environment` 保留为直接漫反射参考，不含 GGX，采样也不抖动。不要把两种命令的亮度差直接当作渲染误差。

### 可选的三角形光源分层采样

默认 `--rt_light_sampling=independent`。若要比较低采样数下的直接光噪声，可在仓库根目录运行：

```powershell
xmake f -m release --rt_cuda=on --rt_light_sampling=stratified -y
xmake build peanut-cli
```

Studio 和 CLI 共用 `Probe.ptx`，选项不写入工程文件。切换后重新构建，并重启使用该 PTX 的程序。
恢复时把 `stratified` 改回 `independent` 再构建。不要把两种构建的结果用于逐位等价测试。

`stratified` 只改变首次散射时发光三角形的选择。每 16 个绝对样本把累计概率区间分成 16 等份，
用样本序号低四位的逆序遍历，并按种子、全图像素号和组号随机异或置换。前 2、4、8 个样本也能分散覆盖区间。
区间内保留原随机数的低 48 位；三角形内取点、后续反弹的采样算法和 MIS 概率计算不变。若抽中发光面自身，会提前返回，因此后续随机数不一定相同。组号不随提交批次重置。
[等时间画质对照](performance.md#三角形光源采样与自适应采样)只覆盖给定场景，不能保证任意灯光分布都受益。

## 离线渲染

```powershell
& $peanut render "$run/double.rayscene" --environment "$run/environment.hdr" `
    --width 960 --height 800 --samples 128 --bounces 6 --seed 42 `
    --output "$run/beauty.exr" --aovs --preview "$run/display.png" --exposure 1
```

`render` 和 `path` 使用同一积分器。`render` 接受两种输入：

- `.rayscene` 快照需要 `--environment FILE.hdr` 和 `--output NEW.exr`。默认自动取景、1280×720、64 SPP、6 跳、种子 0、每批 64 SPP，环境旋转为 0°、强度为 1，PNG 曝光为 0 EV。
- [`.peanut` 工程](studio-project.md)只要求 `--output NEW.exr`。相机、手调构图、环境、材质修改、曝光和采样参数从工程读取。不要附加 `--environment`；若要更换 HDR，请在 Studio 中修改并保存。资源缺失或内容改变时 CLI 返回非零，不会批准重关联或修改工程。

```powershell
& $peanut render 'C:\Scenes\camera.peanut' --output "$run/project.exr" --preview "$run/project.png"
& $peanut render 'C:\Scenes\camera.peanut' --camera 0 --width 1280 --height 960 --samples 256 --output "$run/large.exr"
```

输出目录须已存在，文件名以小写 `.exr`、`.png` 结尾，已有文件不会被覆盖。显式参数只覆盖本次渲染。
`--camera ID` 指定导入相机，工程额外允许 `--camera 0` 切回自动取景路径，沿用工程中的环绕和缩放。
采样与分辨率限制同上。批大小用 `--batch-spp N`，选项和值以空格分隔。
`--rotation` 按度旋转环境，正 90° 把 +X 的光转到 +Z；`--intensity` 为非负线性倍率。
这两项不改变发光材质。进度写入标准错误，100% 表示像素计算完成，写盘成功以退出码为准。

EXR 保存未降噪的线性 RGB，单部件、无压缩、从上往下逐行写入，不截断大于 1 的值。
`--preview` 另写 8 位 PNG；`--exposure` 仅在指定预览时有效，范围 −32 到 32 EV。
每个通道先乘以 2 的 EV 次幂，再做 Reinhard 映射和 sRGB 编码。预览参数不影响 EXR 或采样。

加上 `--aovs` 时，除顶层 `R/G/B` 外还写入以下通道。除三个 UINT32 标识外均为 FLOAT32。

| 通道 | 含义 |
| --- | --- |
| `albedo.R/G/B`、`normal.X/Y/Z` | 线性基色、带法线贴图的世界空间着色法线 |
| `Z` | 沿相机前向轴的深度（米），从相机平面起算，不是到相机的欧氏距离 |
| `material.ID` | 本次渲染的零基材质下标。工程的编辑覆盖按[实例和槽号排序](studio-project.md)，不是跨编辑的稳定 ID。无显式材质或未命中为 0xffffffff |
| `object.high`、`object.low` | 稳定对象 ID 的高、低 32 位，先转为 uint64 再左移高位 32 位并按位或 |
| `emission.R/G/B` | 相机直接看到的发光表面或环境 |
| `direct.R/G/B` | 一次散射，包括首表面直接采样和一次散射后命中光源或环境 |
| `indirect.R/G/B` | 两次及以上散射 |

几何与标识取像素中心一条无抖动射线，未命中时除材质外都为零。
光照分项使用与主图相同的抖动路径，三项之和在浮点舍入范围内等于主图。
边缘像素的中心标识不代表全部样本的覆盖率。

## CPU 载入基线

在同一台机器上用 Release 测量快照读取和 HDR 解码。这个目标不创建 GPU 会话。默认夹具有 262,144 个顶点、522,242 个三角形和一张 2048×1024 的环境贴图。生成器只写新目录；对比两个版本时复用同一份输入和同一个 `rt_rgbe` 设置。

```powershell
$inputDir = 'build/load-input'
xmake f -m release --rt_cuda=detect --rt_rgbe=cpp -y
xmake build peanut-load-benchmark
python -B test/fixtures/load-benchmark/generate.py $inputDir
& build/windows/x64/release/peanut-load-benchmark.exe "$inputDir/grid.rayscene" "$inputDir/sky.hdr" 7
```

CSV 中 `scene` 计入文件读取、分配和快照校验；`environment` 还包含采样表构建。每项第 0 次是本进程首次调用，不保证磁盘缓存为空。其余各次重新打开文件，比较中位数和范围。计时不含返回对象的销毁或指纹计算。`fingerprint` 覆盖网格位置、索引、材质槽、法线、切线、UV 以及环境纹素的 RGB、密度和别名表，便于发现计算差异，不能替代格式校验或完整图像对照。

单独比较 RGBE 转换时，分别用 `--rt_rgbe=cpp`、`--rt_rgbe=zig` 和 `--rt_rgbe=asm` 配置 Release，重建同一目标后执行：

```powershell
& build/windows/x64/release/peanut-load-benchmark.exe rgbe 201
```

`asm` 构建在 `backend` 列报告 `asm-avx512`、`asm-avx2` 或 `asm-cpp`。最后一种表示系统不支持所需指令，实际使用 C++，不能计为汇编成绩。`peanut-environment-check` 除了测试当前选择，还会限制可用指令集，检查较窄路径和标量回退。

固定输入为 4093 个像素的四平面扫描线，不计文件读取、RLE 解包和采样表构建。`first-call` 只测一次，含首次初始化；`hot` 重用同一行，`cold-stream` 轮转约 112 MiB 已访问的输入输出区，不强制清空缓存。后两项每个样本转换 64 行，重复次数可选 1–1000。先核对 `backend`、指纹和逐位校验，再比较每批的中位数、P95、P99 和每秒百万纹素数。小样本只用于检查能否运行。微基准的差异不代表整张 HDR 或首帧的耗时变化。

只测球体 CPU 时，用 `--rt_sphere_simd=zig` 构建 `peanut-spheres-golden`，运行时加 `--require-simd` 排除回退。以下端到端时间包含进程启动和写 PNG，不等同于内核时间：

```powershell
xmake f -m release --rt_sphere_simd=zig -y
xmake build peanut-spheres-golden
hyperfine --warmup 1 --runs 5 'build/windows/x64/release/peanut-spheres-golden.exe --require-simd --width 641 --height 361 --frames 25 --bounces 5 --output build/sphere-bench.png'
xmake f -m release --rt_sphere_simd=detect -y
```

## 网格渲染基线

```powershell
uv run --frozen --project scripts/golden python -B scripts/benchmark_render.py `
    $peanut "$run/double.rayscene" "$run/environment.hdr" "$run/baseline" `
    --width 160 --height 128 --samples 16 --reference 1024 --bounces 6 --runs 5 --warm 5
```

脚本需要新目录。基准默认自动取景，可传 `--camera ID`。参考图用种子 42，低采样各用一个不同种子，
跳过 42。目录中保留每幅 EXR 和 `baseline.json`，包含命令、设备、SDK、输入与程序（含 PTX）的 SHA256、
各次原始数据、中位数、范围和最近秩 P95。`render_metrics` 汇总载入、初始化、加速结构构建、上传和首帧耗时，以及峰值字节数和射线数。比较时固定输入、设备、供电、驱动、编译选项和渲染参数。
所有计时进程退出后，脚本读取完整 EXR，把文件摘要写入 `reference.exr_sha256` 和 `runs[].exr_sha256`。
如果改动应保留精确输出，用[跨提交比较](performance.md#比较)的 `--require-render-parity` 核对摘要和射线数。

- 画质按线性 RGB 全图计算。报告每个种子相对参考的 RMSE、平均图的 RMSE 和各通道有符号均差，
  以及逐像素跨种子总体标准差的均方根。有限采样参考也含噪声，均差不能证明积分器无偏。
- 每个低采样种子启动一个新进程。`render --benchmark N` 在首帧后复用场景与设备资源，
  用完全相同的种子独立重算 N 帧（1–100），只保存最后一帧，向标准输出写一行 `BENCH` JSON。
  新进程不代表清空系统文件缓存或驱动缓存。
- `first_ms` 从进入离线渲染到首帧读回并检查完毕，包括读取与取景（`load_ms`）、会话创建（`setup_ms`）
  和首帧计算。对工程输入，`load_ms` 还包括参数处理、依赖校验、重新导入和应用编辑。上传、GAS 和 IAS 耗时是创建会话的子项，不能重复相加。上传只计初始化时的主机到设备复制调用；
  加速结构构建含临时分配与同步。`frames_ms` 不含初始化和写盘；`wall_ms` 包含整个进程及全部重复帧。
- 吞吐量按像素样本数或实际 OptiX 射线数除以相应时长。射线数包括阴影和可选的 AOV 中心射线。
  帧耗时含计数读回，不等于纯 GPU 内核时间。`peak_bytes` 沿用原估算：取加速结构构建阶段的峰值（含 SBT）和末帧常驻量中较大的一项。它不等于整卡显存占用。
- `BENCH.device_memory.resident_bytes` 是末帧时 `TraceSession` 保留的下列十项容量之和（字节），不是最后一个图块实际写入的字节数。`accel_build_temporary_peak_bytes` 单列一次 GAS 或 IAS 构建所用的最大临时容量（scratch 加临时实例描述符），不计入常驻量，也不能直接加到 `peak_bytes` 上。
  - `geometry_bytes`：顶点位置、三角形和实例几何表；`gas_bytes`、`ias_bytes`：两类加速结构的输出缓冲。
  - `material_bytes`：着色顶点、实例、覆盖、槽和材质表；`texture_bytes`：每张已上传图像的纹素载荷，复用不重复计数。
  - `environment_bytes`、`emitter_bytes`：环境纹素和发光三角形表；`pipeline_bytes`：SBT 和启动参数。
  - `frame_bytes`：会话自有的 RGB 和 AOV 输出；`workspace_bytes`：射线、命中、材质采样、累加及计数缓冲。统计不含外部显示槽、降噪器、驱动、对齐填充、上下文和 OptiX 内部开销。
- 当 `samples` 不超过 `--batch-spp` 时，每个图块只提交一次，不需要跨批累积缓冲。新会话每像素节省 24 字节，启用 AOV 时再节省 72 字节。切回单批不会释放已分配的容量。仅输出到设备的编辑器预览直接写入后台图块，仍需等待完成并通过校验才能呈现。

## 回归

工程重载与跨端图像使用[专用检查](editor.md#回归检查)。以下命令验证原有快照和诊断路径：

```powershell
python -B scripts/test_scene_trace.py $assets $peanut
uv run --frozen --project scripts/golden python -B scripts/test_diagnostics.py $assets $peanut
uv run --frozen --project scripts/golden python -B scripts/test_gpu_materials.py $assets $peanut
uv run --frozen --project scripts/golden python -B scripts/test_environment.py $assets $peanut
uv run --frozen --project scripts/golden python -B scripts/test_path_tracing.py $assets $peanut
uv run --frozen --project scripts/golden python -B scripts/test_render.py $assets $peanut
python -B scripts/test_optix.py $peanut
python -B scripts/verify_pixel_index.py --gpu $peanut
```

第一项还构造一份含三份网格的场景，检查三个实例只引用两份 GAS。第二项读取实际 PNG，
核对双实例、镜像法线、颜色、材质、深度、投影和裁剪。第三项用已知射线检查五个纹理槽、遮罩、双面、镜像和实例覆盖。
第四项用常量环境和单个高亮纹素的解析积分核对线性输出，并检查阴影、随机种子和错误输入。
第五项检查发光面、遮挡、间接光、镜面反射、路径终止与分批一致性。对 `stratified` 构建在命令末尾追加 `--require-stratified`，用固定种子和不同权重的发光面检查 2、4、8、16 SPP 各前缀的受光量。该检查要求实际启用分层，独立采样构建不应加此参数。
第六项用 OpenEXR 独立读取通道，校验线性图、分项光照、整数 ID、曝光和环境旋转，并对共面夹具和直接受光夹具分别比较跨瓦片的所有通道。它还核对显存分项之和与分批累加所需的额外工作区。双实例共享纹理和材质覆盖不会重复计入纹素载荷，这一点由 `peanut-editor-check` 验证。最后两项验证旧探针与像素索引。

不依赖 GPU 的环境表、发光三角形和 GGX 校验可单独运行，第一项使用上文生成的 `environment.hdr`：

```powershell
g++ -std=c++20 -Wall -Wextra -Werror verification/environment.cpp src/rtx/EnvironmentMap.cpp -o "$run/check-environment.exe"
& "$run/check-environment.exe" "$run/environment.hdr"
g++ -std=c++20 -Wall -Wextra -Werror verification/triangle_lights.cpp src/rtx/TriangleLights.cpp src/rtx/ScenePacket.cpp -o "$run/check-lights.exe"
& "$run/check-lights.exe"
g++ -std=c++20 -Wall -Wextra -Werror verification/bsdf.cpp -o "$run/check-bsdf.exe"
& "$run/check-bsdf.exe"
```
