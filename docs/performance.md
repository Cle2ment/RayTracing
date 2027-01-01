# 跨提交性能对照

`scripts/perf_report.py` 读已有基准的原始文件，不启动渲染或修改输入。采集编辑器日志时合并标准输出和错误输出，先检查程序退出码为 0 再导入；日志内容不能证明进程成功退出。每份报告对应一个提交、一种负载、一组参数。先在固定设备上构建并验证两个提交，再交错运行，分别保留每次进程的输出。首次调用不等于操作系统文件缓存已清空。

## 采集

从仓库根目录执行。把 `context.json` 的示例值换成实测配置。同一个提交的多次采集不能混用二进制。`--commit` 填被测程序的完整提交号，不一定是报告工具所在的提交。

```json
{
  "workload": "double-instance",
  "protocol": "320x240, 16 spp, 6 bounces, reference 128, 5 runs, 5 warm",
  "device": "RTX 5070 Ti Laptop GPU",
  "environment": {"os": "Windows x64", "driver": "实际驱动版本", "power": "接电"},
  "inputs": {"scene_sha256": "快照摘要", "hdr_sha256": "环境摘要"},
  "build": {"mode": "release", "rgbe": "cpp", "compiler": "编译器及参数"},
  "artifacts": {"exe_sha256": "程序摘要", "ptx_sha256": "PTX 摘要"}
}
```

```powershell
$sha = git rev-parse HEAD
uv run --no-project python -B scripts/perf_report.py collect render --commit $sha --metadata context.json -o before.json run/baseline.json
```

| 类型 | 每个输入文件 |
| --- | --- |
| `render` | [离线基准](rtx-diagnostics.md) `benchmark_render.py` 的 `baseline.json`，保留每个进程的热帧中位数和 P95 |
| `loading`、`rgbe` | `peanut-load-benchmark` 读取快照和 HDR、或单测解码内核的原始 CSV；不要把行内百分位当成独立样本 |
| `editor-display` | `peanut-display-check` 的完整显示和设备回放日志 |
| `editor-orbit` | `peanut-editor-check --orbit` 的完整日志，要求复位后 `exact=1` |
| `editor-window` | [真实窗口](editor.md)日志，每份仅一次从视口内开始的右拖，保持相同轨迹和时长 |
| `samples` | 有单位和方向的 JSON 样本，适用于构建、资产、内存和发行体积 |

`render` 以 `baseline.json` 中的摘要识别文件，不依赖路径。若在 `context.json` 中填写 `inputs.scene_sha256`、`inputs.hdr_sha256`、`artifacts.exe_sha256` 或 `artifacts.ptx_sha256`，请使用 64 位十六进制摘要，大小写均可。采集和比较时，工具分别核对快照、环境、程序与 PTX 的摘要。省略某个键就不会核验这项声明；其他自定义键不会自动映射到文件。工具不重新读取二进制，也不能从摘要推断 Git 提交。

`editor-window` 的 `drag.frames_per_second` 等于右键按下至松开之间的半分辨率更新数除以拖动秒数。`drag.interval_p95_us` 取这些更新的相邻时间差的 P95。两者记录窗口循环收到更新的节奏，不是显示器刷新率。对照时仍要控制轨迹和时长。旧报告若只记录了 `drag.delivered`，请用原始日志重新执行 `collect`。

窗口日志的 `fast` 标记区分交互帧和静止帧。采集器用第一张静止帧的 `width` 和 `height` 检查后续帧，支持竖屏和奇数尺寸。旧日志没有 `height` 和 `fast`，仍按 800×600 / 400×300 解析。两种日志的负载标识不同，不能混合比较。

例如 `samples` 可以记录同一套构建协议下的不同指标。冷构建和增量构建、禁用缓存和热命中要分开。测 ZIP 时固定打包清单和压缩参数，峰值内存需说明测的是进程工作集、设备有效载荷还是整机占用。

```json
{
  "clean-build": {"phase": "cold", "unit": "ms", "direction": "lower", "values": [42100, 41760]},
  "cache-hit": {"phase": "warm", "unit": "percent", "direction": "higher", "values": [89, 91]}
}
```

## 比较

把第二个提交的报告另存为 `after.json`。报告内含原始日志和本机路径，共享前检查敏感信息。

```powershell
uv run --no-project python -B scripts/perf_report.py compare before.json after.json
uv run --no-project python -B scripts/perf_report.py compare before.json after.json --strict-percent 5
uv run --no-project python -B scripts/perf_report.py compare before.json after.json --require-render-parity
```

工具从原始数据复算统计值，要求除 `artifacts` 外的上下文一致，且采集次数、各项样本数、单位、方向和负载身份匹配。`regression_percent` 为正表示退化。基线为零且有变化时百分比为 `null`，按变化方向判断。输入错误退出 2；默认只报告，指定阈值后任一指标的中位数退化超过阈值退出 1。

`--require-render-parity` 仅用于预期逐字节一致的 `render` 对照。按采集顺序配对，逐份核对参考图和每个种子的 `exr_sha256`，并比较每个低采样种子的射线数。允许两个提交的程序和 PTX 不同。它比对报告中记录的摘要，不重新打开 EXR，也不做浮点容差比较。证据不全或结果不符时退出 2；旧报告仍可普通比较，严格核对需重新运行 `benchmark_render.py` 和 `collect`。

普通 CI 验证解析和比较逻辑，不对共享机器的耗时设门槛。严格比较只用于固定设备；通过 5% 退化检查不代表有 5% 收益。判断是否采用优化时，核对原始分布、首帧与热帧、完整业务路径和图像一致性。对照不同后端时单独报告，不要改写身份字段让工具接受不兼容数据。

## Studio 构建基准

在包含 Peanut 子模块的独立源码副本中运行，避免修改工作区时间戳。每轮从空的构建目录、`tools/peanut-assets/target` 和 `src/ui/target` 开始，保留已下载的 SDK、xrepo 和 Cargo 依赖。记录 Xmake 版本、配置、并行度、缓存和机器负载；不把下载、配置时间算入构建，也不假定系统文件缓存为空。

```powershell
xmake f -m release --rt_cuda=on -y
if ($LASTEXITCODE) { throw 'configure failed' }
function Measure-EditorBuild($log) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    xmake build -j 8 peanut-editor *> $log
    $timer.Stop()
    if ($LASTEXITCODE) { throw "build failed: $log" }
    $timer.Elapsed.TotalMilliseconds
}
Measure-EditorBuild 'initial.log'
1..3 | ForEach-Object { Measure-EditorBuild "unchanged-$_.log" }
foreach ($path in 'src/editor/Panels.cpp', 'src/rtx/ScenePacket.h') {
    $source = Get-Item $path
    1..3 | ForEach-Object {
        $source.LastWriteTimeUtc = [DateTime]::UtcNow
        Measure-EditorBuild "$($source.Name)-$_.log"
    }
}
```

核对每份日志实际重编译的单元，区分时间戳失效和真正的源码修改。若构建缓存跳过了编译，不要把命中时间当作编译耗时。将四组毫秒数分别填入上文的 `samples` 格式，用 `collect samples` 归档。比较全量构建需要多个独立副本，单次结果只用于定位量级。

`0694ff3` 在 Windows x64、Ryzen AI 9 HX 370、Xmake 3.1.3 上的 Release 实测。单元数仅统计 `compiling.release`，不包括 Cargo 内部任务。

| 输入 | 次数 | 耗时中位数（秒） | 范围（秒） | 每次编译单元 |
|---|---:|---:|---:|---:|
| 首次构建 | 1 | 83.22 | — | 41 |
| 无改动 | 3 | 2.63 | 2.41–2.99 | 0 |
| `Panels.cpp` 时间戳 | 3 | 8.10 | 8.01–8.23 | 1 |
| `ScenePacket.h` 时间戳 | 3 | 25.67 | 25.59–26.22 | 19 |

### CPUI 编辑器与输出尺寸解耦

基线为 `b4f108c`，对照版本加入工程输出尺寸、限像素预览和设备内存分项。两者都使用 Peanut `0387a9f`，分别在独立副本中执行上面的命令。Windows x64，Ryzen AI 9 HX 370，Xmake 3.1.3，Release，`--rt_cuda=on`，`-j 8`。表内为秒，中位数［最小值，最大值］。先测基线再测对照，未清空系统缓存，也未固定后台负载。构建样本采集于极窄画面的单像素显示修正之前，该修正不涉及 CLI。

| 构建输入 | 每版次数 | 基线 | 对照 | 中位数变化 | 每次编译单元（两版相同） |
|---|---:|---:|---:|---:|---:|
| 空目录首次构建 | 1 | 118.94 | 121.35 | +2.0% | 35 |
| 无改动 | 3 | 2.08［1.79，2.27］ | 1.89［1.87，2.14］ | −9.1% | 0 |
| `Panels.cpp` 时间戳 | 3 | 5.57［5.24，5.59］ | 5.53［4.98，6.20］ | −0.7% | 1 |
| `ScenePacket.h` 时间戳 | 3 | 16.23［16.07，16.74］ | 18.20［17.24，19.91］ | +12.1% | 20 |

RTX 使用同一台 GeForce RTX 5070 Ti Laptop GPU，驱动 621.47。按[双实例测试](editor.md#双实例测试)生成 `double_instance.glb`，用 `peanut-assets.exe compile` 生成 `reference.rayscene`。两版各运行 5 个独立进程；`$cli` 为对应的 `peanut.exe`，每次使用新的 `$newExr` 路径。

```powershell
& $cli render build/editor-fixture/reference.rayscene --environment examples/lighting/studio_small_09_1k.hdr --width 800 --height 600 --samples 8 --bounces 4 --seed 42 --benchmark 5 --output $newExr
```

| CLI 耗时（毫秒） | 基线 | 对照 | 中位数变化 |
|---|---:|---:|---:|
| `first_ms`，含读取和初始化 | 243.35［230.29，343.88］ | 268.51［250.58，328.83］ | +10.3% |
| `frames_ms[0]`，首帧渲染 | 15.70［15.66，16.15］ | 16.58［15.52，22.09］ | +5.6% |
| 热帧，每进程先取后 5 帧中位数 | 16.91［13.97，18.32］ | 17.81［15.18，18.57］ | +5.4% |

两版 10 份 EXR 的线性 RGB32 逐字节相同，每帧 4,779,590 条射线，`peak_bytes` 均为 30,414,496。对照版的 `resident_bytes` 也是 30,414,496，其中工作区 16,252,928、环境 12,582,912、输出 1,572,864 字节。单次加速结构构建临时峰值为 928 字节，不能再加到常驻量上。详见[诊断口径](rtx-diagnostics.md)。

为检查顺序影响，在同一对副本中交替运行两版，每轮交换先后。下表单列复测结果，变化按两版中位数之比计算。新增 12 份 EXR 与前 10 份的线性 RGB32 全部逐字节一致，两个 `Probe.ptx` 的文件摘要相同。

| 交替复测 | 每版次数 | 基线 | 对照 | 中位数变化 |
|---|---:|---:|---:|---:|
| `ScenePacket.h` 时间戳，秒 | 4 | 16.64［15.53，18.00］ | 16.46［15.92，16.83］ | −1.1% |
| 含初始化首帧，毫秒 | 6 | 258.20［234.42，378.06］ | 257.34［231.17，327.31］ | −0.3% |
| 仅首帧渲染，毫秒 | 6 | 16.12［15.12，19.26］ | 15.74［15.07，20.28］ | −2.4% |
| 热帧，毫秒 | 6 | 15.47［13.69，18.80］ | 16.59［13.99，18.45］ | +7.2% |

交替复测没有重现共享头文件构建和首帧的耗时增长，两版仍各重编 20 个单元。热帧中位数两轮都偏高；交替复测中 6 对有 4 对变慢，单对变化从 −25.6% 到 +33.9%。`Offline.cpp` 在记录帧时间后才汇总显存分项，现有数据不能把差异归因于该统计。后续性能优化应在固定功耗和负载下增加每进程的热帧数。

## 默认实现的实测依据

基线 `40732cb`，Windows x64 Release，Ryzen AI 9 HX 370、RTX 5070 Ti Laptop、驱动 621.47。以下是同机交错运行的中位数，变化率按两组中位数计算。局部内核对照优化版实现，切换默认值则要求完整业务路径稳定改善至少 5%。候选只在隔离副本中构建。

### RTX：着色和遍历

固定 CLI，分别编译原版及两个单独改动的 `Probe.ptx`。着色版在 `SampleMaterial` 的基础色、金属粗糙度、发光和遮蔽贴图均缺失时直接返回材质参数。遍历版在 `__anyhit__material` 先排除目标灯端点，再查源三角形；非阴影射线复用载荷中的像素索引。保留单面、遮罩和自相交检查。

```powershell
& $cli render $scene --environment $hdr --output $newExr --width 320 --height 240 --samples 16 --seed 0 --bounces 6 --aovs --benchmark 11
```

三版按全部 6 种顺序各跑一次。每进程首帧单列，后 11 帧取中位数，再跨进程取中位数。双实例和网格自动取景；[间接光夹具](../scripts/test_path_tracing.py)用 `--camera 2`。下表单位为 ms，首帧只计渲染，不含初始化。

| 场景 | 原版首帧 / 热帧 | 着色首帧 / 热帧 | 遍历首帧 / 热帧 | 原版热帧范围 |
| --- | ---: | ---: | ---: | ---: |
| 双实例 | 8.14 / 7.16 | 7.85 / 7.08 | 8.44 / 6.99 | 6.89–7.58 |
| 网格 | 11.62 / 10.63 | 11.54 / 10.51 | 11.98 / 10.57 | 10.47–10.89 |
| 间接光 | 29.14 / 27.53 | 28.74 / 27.53 | 28.87 / 27.39 | 27.32–28.37 |

54 次计时运行及 7 个小场景的三版对照中，同一输入的 EXR、射线数和设备有效载荷峰值均一致。另用 Nsight Compute 采集网格和间接光的前两次 `optixLaunch`，三版均为 128 寄存器/线程。原版每条指令平均参与线程数分别为 8.97–9.30 和 6.93，不能由此分摊着色与遍历耗时。未锁频，分析器重放不参与计时。热帧最大降幅仅 2.5%，保留原版。

在 `14f0f18` 上沿用这三个场景，对比只清空未命中标志、按是否输出 AOV 分别编译像素路径两个候选。每种场景和 AOV 设置运行 6 组。前者在带 AOV 的网格上热帧中位数降低 5.2%，逐对降幅中位数只有 2.7%，关掉 AOV 后反而慢 0.7%；后者热帧慢 12.6%–18.8%。两者均未合入。

### RTX：图块内的批次同步

双实例快照及配套 HDR，320×240、64 SPP、6 跳、种子 42、开启 AOV。使用 Nsight Systems 单独跟踪 `--batch-spp 4 --benchmark 5`：96 次 OptiX 发射在 GPU 上合计 91.24 ms，98 次 `cuStreamSynchronize` 在主机侧合计 97.92 ms。两段时间可能重叠，不能将等待时间直接算作可消除的开销。

在 `0694ff3` 的独立副本中对照两种提交方式。原版每批上传参数并同步；候选将一个图块各批参数按 16 字节对齐，一次上传到可复用的设备缓冲，按原顺序在同一流提交，最后统一同步。单批仍走原路径。关闭跟踪后交错运行，每组 6 对独立进程，每次 `--benchmark 7`，去掉首帧后先取进程内中位数，再按同轮快慢计算配对变化。

| 每批 SPP | 热帧原版 → 候选（ms） | 热帧配对变化［范围］ | 完整进程配对变化 | 进程快 ≥5% |
|---:|---:|---:|---:|---:|
| 64 | 35.38 → 37.11 | +4.9%［−2.0%, +18.1%］ | +2.4% | 0/6 |
| 4 | 23.31 → 21.42 | −6.8%［−39.9%, +29.1%］ | −7.4% | 4/6 |
| 1 | 30.02 → 25.01 | −17.7%［−27.5%, −12.3%］ | +4.6% | 1/6 |

36 份 EXR 摘要和射线数均一致。每批 1 SPP 时热帧稳定变快，但设备有效载荷增加 16,136 字节，完整进程中位配对耗时反而上升。每批 4 SPP 的结果波动较大，连单批对照也有明显噪声。保留现有同步边界，不把局部热帧收益推广到默认渲染或编辑器。复测时为每次进程提供新的输出文件：

```powershell
& $cli render $scene --environment $hdr --output $newExr --width 320 --height 240 --samples 64 --batch-spp $batch --seed 42 --bounces 6 --benchmark 7 --aovs
```

### RGBE：内核与完整加载

用[载入基准](rtx-diagnostics.md#cpu-载入基线)的 `rgbe 201` 和 `grid.rayscene sky.hdr N`。四版轮换起始位置并反向运行，每轮 8 组，复测反转组序。核对实际后端和指纹；AVX2 版在隔离副本中限制分派上限，不允许整行回退。内核取两轮共 16 组，每批 64 行，每行 4093 像素。完整 HDR 每进程首次加载单列，后续分别重复 5 次和 9 次。

| 后端 | 热行 / 流式批次 ms | HDR 初测首次 / 重复 ms | HDR 复测首次 / 重复 ms |
| --- | ---: | ---: | ---: |
| C++ `/O2` | 0.25975 / 0.29590 | 36.84 / 35.82 | 36.61 / 36.46 |
| Zig ReleaseFast | 0.20835 / 0.28245 | 34.57 / 34.17 | 34.97 / 34.40 |
| AVX2 | 0.15915 / 0.26275 | 35.04 / 35.22 | 35.83 / 35.91 |
| AVX-512F | 0.06475 / 0.25515 | 34.21 / 33.89 | 34.61 / 34.53 |

AVX-512F 相对 Zig 的热行和流式耗时分别降低 68.9% 和 9.7%，但完整 HDR 重复加载初测仅快 0.8%，复测慢 0.4%。相对 C++，16 组中仅 10 组重复加载耗时降低至少 5%。保留 C++ 默认值，Zig 和汇编继续可选。

### 资产编译器：体积与导入时间

从同一份 `tools/peanut-assets` 源码和锁文件分别构建默认版、只设 `[profile.release]` 的 `opt-level = "s"` 版、只设 `lto = "thin"` 版。各用独立空目标目录，命令为 `cargo +stable build --locked --offline --release -j 6 --manifest-path tools/peanut-assets/Cargo.toml --target x86_64-pc-windows-msvc --target-dir $target`。将三版分别替换进同一份发行目录副本，更新校验清单后用 `Compress-Archive` 压缩。模拟 ZIP 仅比较大小，不是发行包。

| 配置 | EXE 字节 | 模拟 ZIP 字节 | 7.49 MB GLB 复测 ms | 126 MB GLB 复测 ms（范围） |
| --- | ---: | ---: | ---: | ---: |
| 默认 | 1,890,304 | 3,508,297 | 64.49 | 246.79（232.48–268.92） |
| `s` | 1,486,848 | 3,328,998 | 71.78 | 281.41（270.52–325.37） |
| `thin` | 1,907,200 | 3,519,000 | 63.33 | 170.88（145.27–204.15） |

每次用新进程执行 `peanut-assets compile-editor $glb $newScene $newDeps`，不启用资产缓存，计入进程启动与写盘。三版全排列初测 6 组，逆序复测 12 组，两种输入各自的快照和依赖清单摘要均一致。`s` 让 EXE 缩小 21.3%，但大文件导入慢 14.0%。`thin` 在大文件上初测和复测分别快 29.0% 和 30.8%，中等文件复测只快 1.8%，且 EXE 和 ZIP 都变大。没有更改默认发行配置。

### 未使用的顶点属性

以 `14f0f18` 为基线，改为直接检查未使用属性的有效字节。以下命令生成 900,000 个顶点、8 组浮点颜色的 GLB（126,001,484 字节）。`--color-mesh` 默认关闭。在同一目录分别构建两版并保留各自的 EXE；每次运行使用新的输出路径。

```powershell
uv run --no-project python -B test/fixtures/load-benchmark/generate.py $inputDir --side 2 --width 8 --color-mesh
cargo +stable build --release --locked --offline --manifest-path tools/peanut-assets/Cargo.toml -j 6
& $exe compile-editor "$inputDir/colors.glb" $newScene $newDeps
```

同机固定 CPU 掩码 `0xf0`，每对交换先后次序。每次新建进程，测到进程退出为止，计时后逐字节核对快照和依赖清单。初测 8 对、复测 12 对。下表为复测耗时；最后一列先逐对计算相对变化，再取中位数。

| 126 MB GLB | 原版 ms（范围） | 直接检查 ms（范围） | 配对变化 |
| --- | ---: | ---: | ---: |
| 不使用资产缓存 | 251.36（234.75–359.29） | 158.69（148.52–192.07） | −36.2% |
| 空缓存首次编译 | 269.88（243.72–303.72） | 183.30（167.47–202.54） | −32.5% |
| 缓存命中 | 138.98（125.07–171.20） | 143.45（130.83–163.46） | −0.8% |

测缓存时给两版各用独立空目录，追加 `--cache-dir $cache`，同一程序第二次复用该目录。初测不使用缓存的配对变化为 −37.4%。两轮共 20 对均更快，复测工作集峰值中位数约 138.3 MiB，基本不变。没有额外颜色集的 7.49 MB 对照文件复测为 67.43 → 66.26 ms，未证实提速。不要将此结果推广到所有 GLB 或缓存命中场景。

### 多张大纹理的解码

以 `5ad8ed0` 为基线，用 `cargo +stable build --locked --release --manifest-path tools/peanut-assets/Cargo.toml` 构建，分别保留两版程序。在同一台 Windows x64 机器上以 `0xff` 进程亲和掩码轮换先后顺序。对 `ABeautifulGame.glb`（42,977,928 字节，SHA-256 `BD7133B4B322AAE97C589B8839DAE8155AD2546ACB35AE32A127E722A959D007`，33 张 JPEG）执行下列命令。每次使用新输出路径；计时覆盖启动、解析、解码、序列化、写盘和退出，逐字节比较快照与清单的时间不计入。变化率为配对耗时变化的中位数。

```powershell
& $assets compile-editor $model $newPacket $newManifest
```

| 无缓存输入 | 对数 | 串行 → 分组解码（ms） | 配对变化［范围］ | 工作集峰值中位数（MiB） |
|---|---:|---:|---:|---:|
| 棋局初测 | 6 | 1647.9 → 1114.7 | −31.1%［−45.7%, −24.9%］ | 612.4 → 631.4 |
| 棋局复测 | 6 | 1801.2 → 1068.3 | −37.5%［−43.0%, −19.2%］ | 612.4 → 617.3 |
| 三张 JPEG 对照 | 8 | 176.1 → 144.9 | −21.7%［−44.1%, −2.1%］ | 76.8 → 96.8 |

三张 JPEG 对照在双实例 GLB 的 BIN 后追加棋局的前三幅图像，并按原顺序在 `bufferViews` 和 `images` 中引用。其快照为 50,332,538 字节。另加 `--cache-dir`，每对使用各自的新目录，第二次复用同一目录。8 对空缓存编译的配对变化为 −26.6%，命中为 +2.7%，均有波动。棋局快照为 580,560,412 字节，超过 64 MiB 上限，不会命中。未观察到小型双实例输入或缓存命中的稳定提速。

另一项独立试验用前五张 JPEG 构造超过缓存上限的快照，在写出前按图像总字节数跳过缓存捕获。9 对空缓存导入的工作集峰值中位数从 150.9 降至 110.2 MiB，但配对耗时只下降 4.4%，其中 3 对变慢。未采用该捷径。

### 连续输入停止后的自动精修

用 `a3c308b` 的显示测试对照固定 110 ms 和[按输入节奏精修](architecture.md)的策略。两版均增加实际最大输入间隔记录；同机 Windows x64 Release、同一 PTX，`peanut-display-check.exe` 依次传入双实例快照、配套 HDR 和另一份网格快照。每轮轮换两版先后顺序，主场景 800×600、8 SPP、种子 42、4 跳。测试见[设备回放](editor.md#回归检查)。

第一次尝试要求输入间隔不超过 22 ms，6 对自动恢复耗时配对中位数反而增加 1.2%。额外测量发现，目标 16 ms 不等于实际输入间隔。改为连续三个间隔均不超过 34 ms 时等待 70 ms，其他输入仍等 110 ms。复测 6 对，每轮实际最大间隔在 30.9–32.6 ms 之间。

| 指标（ms） | 固定等待中位数［范围］ | 自适应中位数［范围］ | 配对变化中位数 |
|---|---:|---:|---:|
| 停止输入到完整呈现 | 178.0［169.4, 189.6］ | 139.4［123.0, 141.4］ | −25.1% |
| 主动松手到完整呈现 | 64.6［60.8, 92.1］ | 61.5［58.7, 76.8］ | −1.2% |
| 拖动时相邻更新间隔 P95 | 30.9［30.3, 31.3］ | 31.0［30.3, 31.3］ | +0.3% |

自动恢复的 6 对均快 17.0% 以上，完整帧线性 RGB 和 AOV 逐字节恢复。快速帧仍按每边一半分辨率渲染。收益来自缩短等待，不代表渲染吞吐量或真实窗口输入帧率提升。若手势中途停顿在 70–110 ms 之间，可能多启动一次随后被取消的精修。

### 三角形光源采样与自适应采样

候选以 `13eee02` 的渲染代码为对照（与 `d6dbbed` 渲染源码相同），同一 Windows x64 Release 构建、RTX 5070 Ti Laptop、驱动 621.47。用 [Haskell 生成器](../tools/peanut-scene-dsl/README.md) 导出默认 `light-grid`（100 块灯）、`area-light`（单灯与遮挡球）和 `material-grid`。前两者配 1×1 全黑 RGBE，后者用双实例夹具的 8×4 环境。两版程序与各自的 `Probe.ptx` 分目录保存，避免切换[构建选项](rtx-diagnostics.md#可选的三角形光源分层采样)后误用同一份设备代码。

```powershell
& $assets compile $glb $scene
& $independent render $scene --environment $hdr --width 320 --height 256 --bounces 6 --samples 1024 --seed 42 --output $reference
& $peanut render $scene --environment $hdr --width 320 --height 256 --bounces 6 --samples 16 --seed $seed --benchmark 9 --output $newExr
```

每对轮换顺序。每个进程计算首帧及 9 个热帧，取热帧中位数。比较两种采样时，共用同一场景的独立采样参考图，按 `scripts/benchmark_render.py` 的口径计算整幅线性 RGB 的 RMSE。配对变化取各对 `候选 / 对照 − 1` 的中位数。参考图仍有噪声，不能据此证明无偏。

先用种子 80、81 校准，再用 1–6 测自适应方案：单批内每像素额外追踪 4 条独立试探路径，不计入成像。若 RGB 均值的极差不超过 `0.1 × (最大值 + 0.01)`，则只取正式样本上限的三分之一（向下取整）。两种灯光场景的上限为 11，材质网格为 9。相对固定 16 SPP，三组热帧耗时分别变化 +3.8%、+8.0%、−1.1%，RMSE 分别增加 25.9%、24.0%、36.8%。单灯场景还超出 5% 的时间容差。未采用此策略。

在三角形选择的累计概率区间内按顺序访问 16 层，虽然整组有效，但 4 SPP 时只覆盖相邻层。种子 7–12 下，灯阵列和单灯的 RMSE 分别增加 18.9% 和 34.1%。改用低四位逆序后，4 SPP 的 RMSE 分别下降 13.6% 和 14.4%。这是等样本数的短序列检查，不是等时间提速结论。

16 SPP 的隔离候选复测使用种子 7–12，每组 6 对，各对热帧耗时变化都在 ±5% 内。下表的时间和误差为中位数，方括号为配对变化范围。

| 场景 | 独立 → 分层热帧（ms） | 热帧变化 | 独立 → 分层 RMSE | RMSE 变化 | 完整进程变化 |
|---|---:|---:|---:|---:|---:|
| 灯阵列 | 16.38 → 16.44 | +1.9%［−2.1%, +3.5%］ | 0.012344 → 0.010179 | −17.6%［−17.9%, −17.3%］ | −1.0%［−7.0%, +6.7%］ |
| 单灯 | 17.04 → 17.07 | +0.3%［−4.2%, +4.2%］ | 0.001689 → 0.001449 | −14.0%［−14.6%, −13.8%］ | −4.0%［−10.6%, +9.7%］ |

新进程首帧的配对变化分别为 −1.9% 和 −2.6%。结论限于相近热帧预算下的直接光画质；没有稳定的完整进程加速，默认仍独立采样。以环境照明为主、光源贡献很不均匀或遮挡复杂时，应按实际场景重测。

用最终 Xmake 开关分别构建并复测 16 SPP，种子 13–18。灯阵列和单灯的 RMSE 配对中位数分别下降 17.8% 和 13.7%，各 6 对均改善。热帧配对中位数变化为 +0.3% 和 −6.8%，但单对波动为 −21.6% 至 +20.0%，本轮只确认画质趋势。没有发光三角形的材质网格 6 对 EXR 全部逐字节相同。另以种子 7、每批 3 SPP 对照隔离实验的整批渲染，两个场景、两种采样方式、4 和 16 SPP 共 8 对 EXR 均一致。
