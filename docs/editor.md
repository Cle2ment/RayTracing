# Peanut Studio：RTX 场景编辑器

`xmake run` 默认启动 Peanut Studio。编辑器和命令行共用 RTX 路径追踪器。
把编辑结果保存为 [`.peanut` 工程](studio-project.md) 后，可以换目录继续编辑，也可以用 CLI 批量出图。
模块依赖和异步保存、呈现的约束见[架构说明](architecture.md)。
要单独启动球体示例，运行 `xmake run peanut-spheres`。

## 启动

- 已有 [Windows 发行包](distribution.md) 时，完整解压后启动 `peanut-editor.exe`。
- 从源码构建时，在仓库根目录运行 `.\scripts\Setup.bat`，然后 `xmake run`。所需 SDK 和工具链见[构建说明](../README.md#build-from-source)。
- 仅重建编辑器用 `xmake build peanut-editor`。需要手工检查两种配置时运行 `.\scripts\Verify.ps1`；关闭 Debug 窗口后才会继续 Release。

### 摄影棚光照

将模型和 [Studio Small 09](../examples/lighting/studio_small_09_1k.hdr) 一起拖入窗口，或用 **HDR**（窄窗口中为 **Open HDR**）切换光照。也可以从仓库根目录启动。例如，将 [A Beautiful Game](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/ABeautifulGame) 的 GLB 另存为 `build/models/ABeautifulGame.glb` 后运行：

```powershell
.\build\windows\x64\release\peanut-editor.exe build/models/ABeautifulGame.glb examples/lighting/studio_small_09_1k.hdr
```

这张实拍 HDRI 来自 Sergej Majboroda 的 [Studio Small 09](https://polyhaven.com/a/studio_small_09)，按 [CC0](https://polyhaven.com/license) 分发。仓库保留 [Poly Haven 的 1K Radiance 原图](https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/1k/studio_small_09_1k.hdr)（1024×512），无需联网。用 `Get-FileHash examples/lighting/studio_small_09_1k.hdr` 核对 SHA-256：`e7cfda5f4e98e623db12b8bfd0184e048488e4855d9c83e2751fb44a32e80c45`。

### 双实例测试

以下命令生成双实例样本，输出目录应专用于测试。这里的 `environment.hdr` 带有用于检查采样方向的彩色亮点，不用于判断模型本色。

```powershell
uv run --frozen --project scripts/golden python -B test/fixtures/instanced-scene/generate.py build/editor-fixture
.\build\windows\x64\release\peanut-editor.exe build/editor-fixture/double_instance.glb build/editor-fixture/environment.hdr
```

## 操作

- 拖入一个 `.glb`、`.gltf` 或 `.rayscene`，可同时拖入一个 `.hdr`。也可分别用 **Open scene** 和 **HDR**（窄窗口中为 **Open HDR**）。
  初始照明为中性常量环境。单独换场景会沿用当前环境。新场景首帧渲染成功后才替换旧文档；失败时保留原画面和编辑。
- 左侧展开场景树，或在视口单击可见表面。点图像内背景取消选择；两侧或上下的留黑区不参与拾取。拾取使用像素中心射线的 64 位实例 ID。
  渲染过程中暂时禁止拾取旧画面。中等宽度时，场景树和检查器共用右栏。窗口更窄时，通过顶部标签在场景树、视口和检查器之间切换。
- **Inspector → Object** 可改名、复制、修改世界位置、旋转和均匀缩放。旋转以度计，依次绕 X、Y、Z 轴施加在导入基底上。
  **Duplicate instance** 只复制当前实例，不复制整棵子树。副本与原件同父，共享网格和贴图；修改基色、金属度、粗糙度或自发光只影响当前实例的所选材质槽。
  放置时按变换后的包围盒沿世界 +X 方向寻找空位，为正视图中高度重叠的物体预留约最大边长 10% 的间隔。若坐标精度不足以分开两者，复制会失败而不改场景。
- **Inspector → Scene** 可切换导入相机。自动取景时按住右键环绕，模型近侧表面跟随鼠标移动；向上滚动放大，向下滚动缩小。
  从已保存的默认视角出发，按整像素拖出再原路返回，只要没有超出俯仰限位（±89°），视角就会精确复原。若没有其他改动，**Unsaved** 随之消失。
  复制后自动取景会纳入新实例；已手动调整的视角保持不动。若副本在画面外，用 **Reset view** 回到自动构图。导入相机不响应环绕和滚轮。
  可调环境强度、环境旋转、曝光、采样数和反弹数。拖动数值旁的手柄或轴标签，或单击数字直接输入。
  改名和选择不重新追踪。曝光和 **Display** 下的两个开关只更新显示，不重新采样。
- **Denoise** 默认关闭。开启后只对静止的完整画面执行 OptiX 降噪，原始线性图、拾取数据和 CLI 输出不变。
  **CUDA / Vulkan interop** 默认开启。关掉后通过主机回读 GPU 生成的 RGBA 图，再上传到 Vulkan。底栏显示实际使用的路径。
- **Inspector → Scene → Output** 设置工程的输出宽高，默认 800×600。选择预设立即生效；自定义宽高需按 **Apply size** 或回车一起提交。每边 1–8192 像素，总数不超过 16,777,216。保存后，CLI 默认按工程尺寸出图。
  窗口缩放只改变图像显示区域。底栏 **Preview** 显示实际预览像素数。静止预览最多 921,600 像素，超出时按同一比例缩小两边并向下取整，不放大小图。相机按原输出宽高比构图。极窄画面的短边在视口内至少显示一个物理像素，绘制与拾取使用同一矩形。
- 环绕、缩放或拖动变换、材质和环境参数时，快速预览将静止预览的每边减半并向下取整（最少 1 像素），使用 1 SPP、最多 2 跳。例如 3840×2160 工程静止时预览 1280×720，拖动时预览 640×360。
  此时噪点会增多，拾取暂时停用。松开鼠标会立即请求按目标画质重新采样。连续快速输入后停顿约 70 ms 也会触发精修；零散滚轮输入仍等待约 110 ms，避免频繁启动完整渲染。
  只有完整图像和对应的拾取数据一起就绪后才重新开放拾取。

## 保存、撤销和重开

工具栏较窄时，未直接显示的文件和编辑命令收在 **…** 菜单中。

| 操作 | 快捷键 | 行为 |
| --- | --- | --- |
| Save | `Ctrl+S` | 首次选择 `.peanut` 路径。以后只更新当前打开的版本，不改写输入模型。 |
| Save As | `Ctrl+Shift+S` | 用新文件名另存，复制独立资产。即使没有未保存的编辑也可使用。 |
| Undo | `Ctrl+Z` | 撤销改名、复制、变换或材质编辑。连续拖动合为一步。 |
| Redo | `Ctrl+Y` 或 `Ctrl+Shift+Z` | 重做已撤销的操作。撤销后另作编辑会清除原来的重做分支。 |

- 最多保留 64 步编辑历史，不复制网格或纹理。选择、导航、相机和曝光等不单独产生撤销步骤。保存时记录选择与材质槽，单独切换选择不标记工程已修改。
- 只有当前修订的完整画面提交成功后才能保存。返回保存点且环境和渲染设置未变时，**Unsaved** 消失。保存失败不清除标记。关闭或替换有未保存编辑的工程时，可选择保存、放弃或取消。
- 打开工程时只拖入一个 `.peanut`，不要同时拖入 HDR。要更换光照，请在打开后使用 **HDR**（窄窗口中为 **Open HDR**）。迁移时连同所有 `assets-*` 目录一起复制；缺件、资源变化和多窗口冲突见[恢复说明](studio-project.md#处理错误)。

### 两张示例图

[单机](../screenshots/studio-camera.png)和[并排](../screenshots/studio-pair.png)来自同一份带贴图的 Blender GLB。模型中的相机机身和底座是两个实例，分别复制、摆放后，只修改右侧相机的基色。展示图由 CLI 以 1280×960、256 SPP 渲染。它们不是交互帧，也不用于逐像素验收。

```powershell
$bin = 'build/windows/x64/release'
& "$bin/peanut-editor.exe" --linear-digest 'C:\Scenes\camera.peanut'
& "$bin/peanut.exe" render 'C:\Scenes\camera.peanut' --output camera.exr --preview camera.png
```

`--linear-digest` 会额外读回未降噪的静止预览，按从上到下、每像素 RGB 三个连续小端 `float32` 打印 `linear_rgb32_sha256`。取 EXR 的 `R/G/B` 平面按相同顺序交错后再算摘要，不要比较整个 EXR 文件的摘要。固定 RTX、程序和 PTX、相机、构图比例、实际像素尺寸、种子、采样序列及跳数，保存前、重开后和 CLI 的线性像素应逐字节相同。若预览缩小后因取整改变了宽高比，CLI 直接指定预览尺寸可能改变构图；逐字节比较宜选未缩小的工程，或能精确等比缩放的尺寸。这个检查不承诺跨显卡或驱动逐位一致。

## 渲染与显示边界

编辑器和球体示例共用 Rust 版 CPUI 界面。GLFW 提供窗口和输入，Peanut 用 Vulkan 合成场景与透明界面。
CPUI 在 CPU 上绘制控件，不读取 GPU 场景纹理。点击和导航只在未遮挡的视口中开始。
构建时 Xmake 调用 Cargo 生成静态库和 CXX 头文件，调用 Vulkan SDK 的 `glslc` 编译合成着色器。
从发行包启动不需要 Cargo 或 Rust。窗口、控制器和显示槽的所有权见[架构说明](architecture.md#编辑器与窗口如何协作)。

- 导入器调用可执行文件同目录的 `peanut-assets.exe compile-editor`，通过临时的
  [v2 快照](scene-packet.md)传递原始名称和父子关系。v1 只显示可恢复的实例和网格关系。
  层级用于浏览和选择，不提供局部变换继承或组编辑。
- `Workspace` 不持有 GUI 或 GPU 资源。`Preview` 在后台按文档身份和修订号接收结果，一次最多一个任务在运行，
  后续输入合并为最新请求。连续拖动时允许当前快速预览完成；松手、开始新的编辑或切换文档后不再接收旧帧。
  完整渲染按块执行，新输入可在块边界中止旧任务。
- 同一渲染线程持有 OptiX 会话。环绕和缩放复用网格及实例加速结构（GAS、IAS）；
  切换导入相机时从绝对变换重新计算相机相对坐标，必要时更新 IAS，以保留远距离场景的精度。
  移动或复制实例复用 GAS 和纹理，修改材质不重建几何。发光体变化会更新灯光采样表。`peanut-editor-check` 关闭再恢复实例的自发光，检查线性图和 AOV 能否逐字节恢复，同时核对几何、纹理和环境没有重复构建或上传。
- CLI 和编辑器共用 `peanut-rtx`、`Probe.ptx` 和线性渲染路径。默认 8 SPP、4 跳、种子 42。
  缩放窗口只改变显示大小。快速预览的样本不混入最终图像。
- 后台线程写入两个 GPU 线性缓冲区中未显示的一个。图形线程核对版本，再按需降噪、调整曝光并转换为 RGBA8。
  新场景首帧提交显示后才替换文档。仅互操作能力不兼容时，编辑器提示并切换到 GPU 回读；设备或求交错误直接报错，不使用球体后端。
- 互操作模式下，CUDA 和 Vulkan 通过外部信号量轮流使用共享缓冲区。Vulkan 仍要把图像复制到采样纹理；
  完整帧的拾取信息也仍需读回。同步协议的证明范围见 [CUDA/Vulkan 显示交接](../verification/README.md#cudavulkan-显示交接)。

## HDR 解码器

Studio、CLI 和工程测试通过同一个 Xmake 选项 `rt_rgbe` 选择 HDR 行解码器。默认 `cpp` 不要求安装 Zig。实验范围只包括 RLE 解包后从四个字节平面到线性 RGB 的转换。文件校验、非 RLE 像素、采样表和 GPU 上传仍由原来的代码处理。

| 值 | 构建条件 | 运行方式 |
| --- | --- | --- |
| `cpp` | MSVC | C++ 标量基准，按指数查双精度缩放表 |
| `zig` | `PATH` 中的 Zig，CI 使用 0.17.1 | Zig 生成 x64 MSVC 对象，宿主仍用 MSVC 链接。内核在 Debug 和 Release 下均使用 `ReleaseFast` |
| `asm` | Windows x64、MSVC 的 `ml64` | 按 Windows 报告的可用指令集选择 AVX-512F（16 像素）或 AVX2（8 像素），否则走 C++。不足整块的尾部由 C++ 处理，不需要 Zig |

从仓库根目录运行。把 `--rt_rgbe=zig` 改为 `--rt_rgbe=asm` 即可测试汇编路径。检查不需要 GPU。除了读取实际 HDR 和验证采样概率，还会对照标量公式逐位检查全部尾数与指数的组合、随机行宽和输出边界。性能对照见 [CPU 载入基线](rtx-diagnostics.md#cpu-载入基线)。

```powershell
python -B test/fixtures/instanced-scene/generate.py build/rgbe-fixture
xmake f -m release --rt_cuda=off --rt_rgbe=zig -y
xmake build peanut-environment-check
& build/windows/x64/release/peanut-environment-check.exe build/rgbe-fixture/environment.hdr
xmake f -m release --rt_cuda=detect --rt_rgbe=cpp -y
```

Xmake 会记住后端。要在应用中试用，配置 `--rt_cuda=on` 和所选 `--rt_rgbe` 后，重新构建 `peanut-editor`、`peanut-cli`。球体示例使用独立选项 `rt_sphere_simd`，不受 `rt_rgbe` 影响。

CI 在 Windows 上构建 Zig 解码器和球体 SIMD 内核，在 Linux 上验证 C++ 解码器和 Rust 工具。在仓库根目录运行 `zig fmt --check src examples/spheres/src`，检查解码器和球体 SIMD 内核的格式。

## Rust 开发与构建

[项目工具链](../rust-toolchain.toml) 让 rustup 在仓库内默认使用滚动更新的 nightly，不改变系统默认值。Xmake 构建、发行打包、必过的 CI 检查和格式化仍指定 stable。只构建 Studio 或 CLI 时不需要安装 nightly。

用 `rustc -Z help | Select-String polonius` 查看当前 nightly 的默认借用检查器。提交前从仓库根目录检查两个 Rust 包，确认 stable 也能接受同样的代码。编辑器自动格式化时也请选用 stable 的 rustfmt。

```powershell
$PSNativeCommandUseErrorActionPreference = $true
$ErrorActionPreference = 'Stop'
foreach ($manifest in 'src/ui/Cargo.toml', 'tools/peanut-assets/Cargo.toml') {
    cargo check --manifest-path $manifest --locked --all-targets
    cargo +stable fmt --manifest-path $manifest --check
    cargo +stable clippy --manifest-path $manifest --locked --all-targets -- -D warnings
}
```

[Nightly Polonius 检查](../.github/workflows/verification.yml) 在 Windows 上分别运行两个包的 Clippy 和测试。只有该任务设置 `RUSTFLAGS=-Zpolonius=next`，失败不会阻塞 stable 检查。不要把这个选项写入全局环境变量。

## 回归检查

先用 `cargo +stable test --locked --manifest-path src/ui/Cargo.toml` 检查离屏界面、输入和透明像素。此检查和下面四项都不需要 RTX。`peanut-workspace-check` 直接调用编辑命令，验证对象选择、手势合并、锁定、撤销重做和失败回滚，不加载窗口或 CPUI。`peanut-preview-check` 用虚拟时钟交错触发 128 次候选加载，验证过期结果、回滚失败和重试都不能让未呈现的修订进入保存流程。先生成启动示例中的文件，确保 `reference.rayscene` 尚不存在。从仓库根目录执行：

```powershell
$bin = 'build/windows/x64/release'
$data = 'build/editor-fixture'
xmake f -m release --rt_cuda=off -y
xmake build peanut-workspace-check
xmake run peanut-workspace-check
xmake build peanut-preview-check
xmake run peanut-preview-check
xmake build peanut-document-check
xmake run peanut-document-check
xmake build peanut-project-check
& "$bin/peanut-assets.exe" compile "$data/double_instance.glb" "$data/reference.rayscene"
& "$bin/peanut-project-check.exe" "$data/double_instance.glb" "$data/environment.hdr" "$data/reference.rayscene"
xmake f -m release --rt_cuda=detect -y
```

第一项检查视口输入、复制布局、材质隔离、撤销和重做。预览测试检查请求合并、精修和加载回滚；文档测试检查保存期间的编辑、失败和关闭保护。最后一项检查工程迁移、重关联、版本和摘要、冲突及失败回滚。测试会在临时目录中改坏快照和 HDR 副本的文件头，确认解码失败时保留原清单，修复副本后可以立即重载。以下检查需要 RTX，在同一 PowerShell 会话中继续：

```powershell
xmake build peanut-editor
xmake build peanut-cli
xmake build peanut-editor-check
& "$bin/peanut-editor-check.exe" "$data/double_instance.glb" "$data/environment.hdr" "$data/reference.rayscene"
uv run --frozen --project scripts/golden python -B scripts/test_project.py "$bin/peanut-editor-check.exe" "$bin/peanut.exe"
```

`test_project.py` 移走原始资产目录后再重开工程，覆盖自动取景、导入相机、手动取景、物体平移、共同父节点平移、先改材质再复制，以及按相反顺序编辑多个材质槽。编辑器侧检查重载前后的线性图和 AOV，脚本独立读取 CLI 的 EXR，逐字节比较线性 RGB 与全部 19 个辅助通道，包括对象 ID 的高、低 32 位，并验证 PNG 曝光及拒绝路径。

`peanut-editor-check` 先用无效 PTX 检查构造失败后的上下文恢复，再用有效 PTX 发射射线。几何测试复制一个实例，验证两个位置分别命中稠密索引 0 和 1、复制时只重建 IAS。重排相同数量的实例后，显存峰值不变，两个低 32 位相同的对象仍在各自位置输出正确的 64 位 ID。增量更新还必须拒绝引用尚未构建 GAS 的网格。

实机测试以 160×120、4 SPP 比较编辑器导入与离线渲染的线性像素，逐像素核对拾取，以近侧三角形的屏幕位置验证四向拖动、缩放和复位，
并核对增量更新计数、线性图和 AOV。环绕往返测试不调用重置：先确认图像已改变，再分 81 步拖回原点，检查是否恢复自动构图和原工程设置，并逐字节比对往返前后的线性 RGB 和所有 AOV。另用仓库内的远距场景检查导入相机精度。请在仓库根目录运行。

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
& "$bin/peanut-display-check.exe" --interop-failures
& "$bin/peanut-display-check.exe" "$data/reference.rayscene" "$data/environment.hdr"
& "$bin/peanut-editor.exe" --timings "$data/double_instance.glb" "$data/environment.hdr"
```

`peanut-display-check` 的常规场景测试还会用测试宿主替代 CPUI 面板，驱动同一个 `EditorController` 和真实 GPU 显示槽。
它会保存并交替重开 3840×2160 和 321×517 工程，对比缩小后的 1280×720 预览与同尺寸离线线性图，检查竖屏边缘拾取、160×258 交互预览、精修和降噪尺寸切换。`resize_rollback=passed` 表示新尺寸的帧因无效亮度被拒绝后，原纹理仍能复用。`peanut-workspace-check` 另测 1×8192 和 8192×1 画面的显示与拾取边界。
检查曝光、降噪和传输方式修改是否沿用原槽，取消替换是否保留未保存的文档，以及重新采样时能否禁用旧拾取、完成后发布另一槽。同一帧修改曝光和采样数时，测试还会让宿主拒绝重显一次，验证新采样任务仍能完成。通过时输出 `editor_controller=passed` 和 `redisplay_recovery=1`。

`--interop-failures` 在真实 CUDA 映射建立后模拟首次提交失败，确认构造失败不会留下映射。可恢复的等待错误不提供完成证据：对象析构后，测试先确认 GPU 资源仍在，再等待真实栅栏并执行延迟回收。模拟设备丢失时则先等真实栅栏，再注入终止错误，不会让设备真正掉线。

每个用例按句柄跟踪 13 项资源，包括构造时关闭的 3 个 Win32 导出句柄。检查每项恰好释放一次，且 CUDA 映射先于导入内存、导入对象先于 Vulkan 所有者释放。这里验证的是清理调用及其可见结果，不测驱动内部占用。预期日志含提交错误 `-2`、等待错误 `-1` 和 `-4`，以退出码 0、`interop_failures=passed` 和 `resources=balanced` 为准。不要把这份日志合入显示性能报告。

正常显示检查需要可用的图形桌面、CUDA/Vulkan 互操作和 OptiX 降噪。末尾可追加第二份不同的 `.rayscene`。
两份快照分别用离线渲染生成参考图，`offline_references_differ=1` 才能区分两幅图。
测试还分别在 CUDA 发出就绪信号前后取消写入，确认未经同步的提交被拒绝。测试直接查询缓冲地址，验证析构后 CUDA 映射已解除，再继续呈现。
测试注入首次显示失败、取消在途替换、交替提交两种传输方式，并在 8 次重载中记录可用显存。
`free_bytes` 受其他 GPU 进程影响，应比较同一场景多次重载的趋势。

- 逐字节比较设备线性图与离线结果，并检查降噪不改写原图。两种传输的 RGBA8 在 Vulkan 上传前逐字节比较；
  原图另与 CLI 的 CPU 预览对照，允许 RGB 每通道相差 1 级。检查最终窗口时，固定视角和窗口尺寸，切换互操作后只比较视口图像区域。
- `init_to_first_frame_ms` 从创建应用前计至首次显示队列完成，不含进程创建。`hot_mode` 每种模式预热后采集 32 次，
  包括编码、传输和 Vulkan 队列等待，不含截图和交换链。首次降噪计时含捕获，先执行的路径还包含初始化。
- `motion_steps` 回放 120 步，记录交付数、相邻更新间隔 P95 和恢复完整画质耗时。它不绘制编辑器界面。`settle_ms` 测主动松手；另以 16 ms 为目标间隔连续输入 8 次（`max_input_gap_ms` 记录实际最大间隔）而不发松手事件，`pause_to_full_ms` 从最后一次输入计到自动恢复完整画面。两者分开统计。恢复后须能拾取和保存，线性 RGB 与 AOV 必须和同视角的完整帧逐字节一致。
  要测实际窗口，在 `--timings` 模式连续右拖再松开。`window_us` 是提交新图后下一次窗口循环的时间戳，
  起点为应用初始化前。`width`、`height` 为实际预览尺寸，`fast=1` 表示交互预览。`trace_resident_bytes` 为已呈现帧对应的 [RTX 会话常驻量](rtx-diagnostics.md)，`film_slots_bytes` 单列两个线性显示槽的总容量，不含降噪、交换链及互操作缓冲。
  `pointer_us` 记录右键按下、松开时的坐标和视角。先确认按下点在视口内，再计算该段相邻 `fast=1` 时间戳之差。
  这个间隔包含界面和呈现调用，不代表物理屏幕延迟。

`peanut-display-check.exe --drop EXPECTED_SHA256 FILE [ENVIRONMENT.hdr]` 先通过 GLFW 回调检查同一帧内按下后移动是否保留按压位置，再向本进程的隐藏窗口投递 Unicode `WM_DROPFILES`，经过 GLFW 回调、延迟打开、提交和线性摘要检查。工程只传一个文件。随后进入真实窗口循环，并调整窗口尺寸，检查 CPUI 与 GPU 合成路径能否继续运行。此测试不模拟资源管理器跨进程拖动，也不能代替真实鼠标操作。

### 快照读取与设备回放

设备为 RTX 5070 Ti Laptop GPU，CUDA 13.5、OptiX 9.1，Release。比较三种构建：直接读取快照的基线（`afdd26b`）、先计算快照摘要再解码的串行校验版，以及同时计算摘要和解码的并行校验版。后两者都校验完整文件，并行版还包含整像素环绕修复。Avocado 和 49 实例棋盘各跑 6 轮，每轮依次启动三个独立进程，6 轮覆盖全部运行顺序。36 次运行各完成 8 次重载，未清空驱动或系统缓存。

复测时，在三个独立构建目录中分别运行同一命令。`$primary` 为 `Avocado.rayscene` 或 `ABeautifulGame.rayscene`，`$hdr` 和 `$other` 分别为双实例测试场景的 `environment.hdr` 和对应快照。参数都用绝对路径。每版都用自己目录里的 `Probe.ptx`，三份 PTX 字节一致。

```powershell
& "$bin/peanut-display-check.exe" $primary $hdr $other
```

静止画面为 800×600、8 SPP、4 跳、种子 42，运动时按 60 Hz 输入 120 步。首帧从初始化开始计时，热显示在首帧之后单独测量。除交付帧数外，单位均为毫秒。每格为 6 轮中位数［最小值，最大值］。更新间隔和两种热显示耗时先在每轮内取 P95。最后两列以并行版中位数分别除以直读和串行版中位数，再减一。

| 场景 | 指标 | 直读快照 | 串行校验 | 并行校验 | 相对直读 | 相对串行 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Avocado | 首帧 | 1719.21［1121.36，2182.84］ | 1658.98［1122.25，2805.00］ | 1538.68［1445.36，1905.33］ | -10.5% | -7.3% |
| Avocado | 交付帧数 | 118［118，118］ | 118［118，118］ | 118［118，118］ | 0.0% | 0.0% |
| Avocado | 更新间隔 P95 | 18.519［17.809，22.325］ | 18.120［17.570，19.782］ | 18.645［17.502，19.260］ | +0.7% | +2.9% |
| Avocado | 恢复完整画质 | 44.946［39.319，104.151］ | 43.816［36.001，83.865］ | 44.693［38.715，49.239］ | -0.6% | +2.0% |
| Avocado | 热显示：互操作 P95 | 0.8507［0.4907，9.7612］ | 0.8649［0.5601，0.9926］ | 0.7775［0.5043，1.8837］ | -8.6% | -10.1% |
| Avocado | 热显示：回读 P95 | 1.3351［1.0275，7.7383］ | 1.1908［1.0614，1.4607］ | 1.0719［0.8346，1.3440］ | -19.7% | -10.0% |
| 棋盘 | 首帧 | 2018.61［1740.97，2749.79］ | 2455.44［2118.79，2968.61］ | 2034.13［1750.84，2571.12］ | +0.8% | -17.2% |
| 棋盘 | 交付帧数 | 118［118，118］ | 118［118，118］ | 118［118，118］ | 0.0% | 0.0% |
| 棋盘 | 更新间隔 P95 | 17.864［17.665，18.577］ | 17.803［17.647，17.989］ | 17.834［17.475，18.274］ | -0.2% | +0.2% |
| 棋盘 | 恢复完整画质 | 41.555［37.486，47.744］ | 40.353［37.952，50.688］ | 43.145［38.183，45.633］ | +3.8% | +6.9% |
| 棋盘 | 热显示：互操作 P95 | 0.6293［0.5502，1.0766］ | 0.9047［0.3845，1.1079］ | 0.6209［0.3693，0.7501］ | -1.3% | -31.4% |
| 棋盘 | 热显示：回读 P95 | 0.9512［0.6481，1.2239］ | 1.0678［0.9711，1.2282］ | 1.1660［0.8524，1.6917］ | +22.6% | +9.2% |

棋盘快照约 554 MiB，并行校验的首帧在 6 轮中有 5 轮比串行校验快。按两组中位数计算，首帧缩短 421 ms（17.2%）；按每轮配对差值计算，中位数为 327 ms，单轮从慢 147 ms 到快 1,183 ms 不等。Avocado 约 48 MiB，6 轮中有 4 轮更快，中位数缩短 7.3%。

两场景的三种构建在这组测试中均交付了 118/120 帧。并行校验相对串行校验的更新间隔 P95 中位数，Avocado 增加 0.53 ms，棋盘增加 0.03 ms。另一组同样覆盖全部顺序的测试中，棋盘首帧中位数缩短 15.8%，Avocado 却增加 2.6%；三种构建都出现过交付不足 80 帧、恢复画质超过 200 ms 的轮次。大快照首帧的改善在两组测试中方向一致，小快照和持续交互则不能据此断言提速。

### 窗口内四向拖动回放

在同一台机器上，用直读快照的基线编辑器和支持工程保存的编辑器分别制作测试副本。两者在当时的界面框架消费事件前注入相同的右键拖动轨迹，不直接设置相机角度。输入是示例图所用的相机 GLB 和双实例测试场景的 HDR，窗口为 1440×860，DPI 倍率为 2，开启互操作，关闭降噪。每轮各启动一次两版程序，交替先后顺序，共 6 轮。

首张完整画面提交后，向右、左各拖 138 像素，再向上、下各拖 111 像素。每段计划用 1.35 秒走 81 步，按单调时钟取当前位置；窗口跟不上时不补发过期事件。表中为每版 24 段的中位数［最小值，最大值］，时间单位为毫秒。快速帧只计按下到松开之间的交付，更新间隔先在每段内取 P95。变化量按两版中位数计算。

| 指标 | 基线编辑器 | 工程编辑器 | 变化 |
| --- | ---: | ---: | ---: |
| 有效移动步数 | 81［81，81］ | 81［80，81］ | 0.0% |
| 运动中交付帧数 | 80［79，80］ | 80［79，80］ | 0.0% |
| 按下至首张预览 | 34.80［23.18，54.91］ | 31.14［22.88，42.45］ | -10.5% |
| 更新间隔 P95 | 24.45［19.98，29.31］ | 22.90［18.96，27.92］ | -6.3% |
| 松手至恢复完整画质 | 74.32［54.36，127.71］ | 70.32［57.30，112.61］ | -5.4% |

两版各计划输入 1,944 步，分别处理了 1,944 和 1,943 步。基线编辑器每轮返回原点后都留下微小角度偏差。工程编辑器 6 轮都恢复了自动构图和保存点，800×600 线性 RGB 与各自的起始图逐字节一致。

这里测到的是应用收到输入后，直到新画面提交后的下一次窗口循环。回放经过编辑器、RTX 预览和窗口呈现，但绕过了系统鼠标和 GLFW 输入回调。此前手动右拖时测得的更新间隔 P95 约为 48–64 ms，场景和输入不同，不宜与表中数据直接比较。
