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
