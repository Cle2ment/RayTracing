# Peanut Studio：RTX 场景编辑器

`peanut-editor` 是独立的 Windows 编辑器。默认构建和 `xmake run RayTracing` 仍然使用球体示例。
编辑器的修改只保留在内存中，**成功打开另一场景或退出会丢弃当前编辑**。不会改写原始资产。

## 启动

使用与 [RTX 命令行](rtx-diagnostics.md) 相同的 NVIDIA 驱动、CUDA、OptiX 9.1 和 MSVC 环境，
另需 Vulkan SDK、已初始化的 Peanut 子模块和 Rust stable。仓库根目录执行：

```powershell
xmake f -m release --rt_cuda=on -y
xmake build peanut-editor
xmake run peanut-editor
```

也可以把场景和可选的 HDR 文件作为启动参数。下面生成项目的双实例场景，输出目录应专用于测试：

```powershell
uv run --frozen --project scripts/golden python -B test/fixtures/instanced-scene/generate.py build/editor-fixture
.\build\windows\x64\release\peanut-editor.exe build/editor-fixture/double_instance.glb build/editor-fixture/environment.hdr
```

## 操作

- 拖入一个 `.glb`、`.gltf` 或 `.rayscene`，可同时拖入一个 `.hdr`。也可分别用 **Open scene** 和 **Open HDR**。
  初始照明为中性常量环境。单独换场景会沿用当前环境。新场景首帧渲染成功后才替换旧文档；失败时保留原画面和编辑。
- 左侧展开场景树，或在视口单击可见表面。点图像内背景取消选择；两侧或上下的留黑区不参与拾取。拾取使用像素中心射线的 64 位实例 ID。
  渲染过程中暂时禁止拾取旧画面。窗口较窄时通过顶部标签切换面板。
- **Inspector → Object** 可改名、复制、修改世界位置、旋转和均匀缩放。旋转以度计，依次绕 X、Y、Z 轴施加在导入基底上。
  复制的是单个实例，不是整棵子树。副本与原件共享网格和贴图。选中材质槽后修改基色、金属度、粗糙度或自发光，只影响当前实例的该槽。
- **Inspector → Scene** 可切换导入相机。自动取景时按住右键环绕，模型近侧表面跟随鼠标移动；向上滚动放大，向下滚动缩小。
  **Reset view** 恢复初始构图。导入相机不响应环绕和滚轮。
  可调环境强度、环境旋转、曝光、采样数和反弹数。拖动数值或按住 Ctrl 单击输入。
  改名和选择不重新追踪。曝光和 **Display** 下的两个开关只更新显示，不重新采样。
- **Denoise** 默认关闭。开启后只对静止的完整画面执行 OptiX 降噪，原始线性图、拾取数据和 CLI 输出不变。
  **CUDA/Vulkan interop** 默认开启。关掉后通过主机回读 GPU 生成的 RGBA 图，再上传到 Vulkan。底栏显示实际使用的路径。
- 环绕、缩放或拖动变换、材质和环境参数时，视口临时使用 400×300、1 SPP、最多 2 跳的快速预览。
  此时噪点会增多，拾取暂时停用。松开鼠标或最后一次输入后停顿约 110 ms，编辑器会按目标画质从头采样。
  只有完整图像和对应的拾取数据一起就绪后才重新开放拾取。

## 渲染与显示边界

编辑器使用 Peanut、GLFW、Dear ImGui docking 和 Vulkan。选择这套组合是为了复用现有窗口、纹理和资源释放流程，
并不代表它比其他框架渲染得更快。Qt Widgets 的树表和撤销框架更成熟，但
[嵌入原生窗口](https://doc.qt.io/qt-6/qwidget.html#createWindowContainer)有叠放、焦点等限制。
如果系统无障碍、复杂文本输入或多文档成为硬要求，应重新评估桌面控件框架。

- 导入器调用可执行文件同目录的 `peanut-assets.exe compile-editor`，通过临时的
  [v2 快照](scene-packet.md)传递原始名称和父子关系。v1 只显示可恢复的实例和网格关系。
  层级用于浏览和选择，不提供局部变换继承或组编辑。
- `Workspace` 不持有 GUI 或 GPU 资源。`Preview` 在后台按文档身份和修订号接收结果，一次最多一个任务在运行，
  后续输入合并为最新请求。连续拖动时允许当前快速预览完成；松手、开始新的编辑或切换文档后不再接收旧帧。
  完整渲染按块执行，新输入可在块边界中止旧任务。
- 同一渲染线程持有 OptiX 会话。环绕和缩放复用网格及实例加速结构（GAS、IAS）；
  切换导入相机时从绝对变换重新计算相机相对坐标，必要时更新 IAS，以保留远距离场景的精度。
  移动或复制实例复用 GAS 和纹理，修改材质不重建几何。发光体变化会更新灯光采样表。
- CLI 和编辑器共用 `peanut-rtx`、`Probe.ptx` 和线性渲染路径。静止视口为 800×600，默认 8 SPP、4 跳、种子 42。
  缩放窗口只改变显示大小。快速预览的样本不混入最终图像。
- 后台线程写入两个 GPU 线性缓冲区中未显示的一个。图形线程核对版本，再按需降噪、调整曝光并转换为 RGBA8。
  新场景首帧提交显示后才替换文档。仅互操作能力不兼容时，编辑器提示并切换到 GPU 回读；设备或求交错误直接报错，不使用球体后端。
- 互操作模式下，CUDA 和 Vulkan 通过外部信号量轮流使用共享缓冲区。Vulkan 仍要把图像复制到采样纹理；
  完整帧的拾取信息也仍需读回。同步协议的证明范围见 [CUDA/Vulkan 显示交接](../verification/README.md#cudavulkan-显示交接)。

## 回归检查

`peanut-workspace-check` 检查文档、变换、材质隔离和视口输入，不要求 RTX。以下实机对照需先生成上述测试场景，
并确保 `reference.rayscene` 尚不存在：

```powershell
xmake run peanut-workspace-check
xmake build peanut-editor-check
$bin = 'build/windows/x64/release'
$data = 'build/editor-fixture'
& "$bin/peanut-assets.exe" compile "$data/double_instance.glb" "$data/reference.rayscene"
& "$bin/peanut-editor-check.exe" "$data/double_instance.glb" "$data/environment.hdr" "$data/reference.rayscene"
```

实机测试以 160×120、4 SPP 比较编辑器导入与离线渲染的线性像素，逐像素核对拾取，以近侧三角形的屏幕位置验证四向拖动、缩放和复位，
并核对增量更新计数、线性图和 AOV。另用仓库内的远距场景检查导入相机精度。请在仓库根目录运行。

同一测试程序还可回放相机轨迹，场景参数可换成实际使用的模型：

```powershell
& "$bin/peanut-editor-check.exe" --orbit "$data/reference.rayscene" "$data/environment.hdr"
```

每次启动记录载入至首帧、5 次完整画质更新，再以 60 Hz 发送 120 次转动输入。
`frames` 是拖动期间交付的预览帧数，`interval_ms` 是回放端观察到的更新间隔；
`settle_ms` 从松手并复位视角算到完整图像返回。`exact=1` 表示恢复后的线性图与初始图逐字节一致。
退出码 2 表示拖动期间没有新帧，1 表示执行或校验失败。回放不含 GUI、色调映射或 Vulkan 呈现时间。

### RTX 显示与窗口

在刚才的 PowerShell 会话中继续：

```powershell
xmake build peanut-display-check
& "$bin/peanut-display-check.exe" "$data/reference.rayscene" "$data/environment.hdr"
& "$bin/peanut-editor.exe" --timings "$data/double_instance.glb" "$data/environment.hdr"
```

显示检查需要可用的图形桌面、CUDA/Vulkan 互操作和 OptiX 降噪。末尾可追加第二份不同的 `.rayscene`。
两份快照分别用离线渲染生成参考图，`offline_references_differ=1` 才能区分两幅图。
测试注入首次显示失败、取消在途替换、交替提交两种传输方式，并在 8 次重载中记录可用显存。
`free_bytes` 受其他 GPU 进程影响，应比较同一场景多次重载的趋势。

- 逐字节比较设备线性图与离线结果，并检查降噪不改写原图。两种传输的 RGBA8 在 Vulkan 上传前逐字节比较；
  原图另与 CLI 的 CPU 预览对照，允许 RGB 每通道相差 1 级。检查最终窗口时，固定视角和窗口尺寸，切换互操作后只比较视口图像区域。
- `init_to_first_frame_ms` 从创建应用前计至首次显示队列完成，不含进程创建。`hot_mode` 每种模式预热后采集 32 次，
  包括编码、传输和 Vulkan 队列等待，不含截图和交换链。首次降噪计时含捕获，先执行的路径还包含初始化。
- `motion_steps` 回放 120 步，记录交付数、相邻更新间隔 P95 和恢复完整画质耗时。它不绘制编辑器界面。
  要测实际窗口，在 `--timings` 模式连续右拖再松开。`window_us` 是提交新图后下一次窗口循环的时间戳，
  起点为应用初始化前。`pointer_us` 记录右键按下、松开时的坐标和视角。先确认按下点在视口内，再计算该段相邻 `width=400` 时间戳之差。
  这个间隔包含界面和呈现调用，不代表物理屏幕延迟。
