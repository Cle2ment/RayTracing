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
uv run --frozen --project scripts/golden python -B test/fixtures/p0/generate.py build/editor-fixture
.\build\windows\x64\release\peanut-editor.exe build/editor-fixture/double_instance.glb build/editor-fixture/environment.hdr
```

## 操作

- 拖入一个 `.glb`、`.gltf` 或 `.rayscene`，可同时拖入一个 `.hdr`。也可分别用 **Open scene** 和 **Open HDR**。
  初始照明为中性常量环境。单独换场景会沿用当前环境。新场景首帧渲染成功后才替换旧文档；失败时保留原画面和编辑。
- 左侧展开场景树，或在视口单击可见表面。点背景取消选择。拾取使用像素中心射线的 64 位实例 ID。
  渲染过程中暂时禁止拾取旧画面。窗口较窄时通过顶部标签切换面板。
- **Inspector → Object** 可改名、复制、修改世界位置、旋转和均匀缩放。旋转以度计，依次绕 X、Y、Z 轴施加在导入基底上。
  复制的是单个实例，不是整棵子树。副本与原件共享网格和贴图。选中材质槽后修改基色、金属度、粗糙度或自发光，只影响当前实例的该槽。
- **Inspector → Scene** 可切换导入相机。自动取景时在视口右键拖动环绕、滚轮缩放，**Reset view** 恢复初始构图。
  可调环境强度、环境旋转、曝光、采样数和反弹数。拖动数值或按住 Ctrl 单击输入。
  改名和选择不重新追踪；曝光只更新显示，不修改线性结果。

## 渲染与显示边界

编辑器使用 Peanut、GLFW、Dear ImGui docking 和 Vulkan。选择这套组合是为了复用现有窗口、纹理和资源释放流程，
并不代表它比其他框架渲染得更快。Qt Widgets 的树表和撤销框架更成熟，但
[嵌入原生窗口](https://doc.qt.io/qt-6/qwidget.html#createWindowContainer)有叠放、焦点等限制。
如果系统无障碍、复杂文本输入或多文档成为硬要求，应重新评估桌面控件框架。

- 导入器调用可执行文件同目录的 `peanut-assets.exe compile-editor`，通过临时的
  [v2 快照](scene-packet.md)传递原始名称和父子关系。v1 只显示可恢复的实例和网格关系。
  层级用于浏览和选择，不提供局部变换继承或组编辑。
- `Workspace` 不持有 GUI 或 GPU 资源。`Preview` 在后台按文档身份和修订号接收结果，一次最多一个任务在运行，
  排队的编辑合并为最新请求。每次渲染重新建立 OptiX 会话，复用已导入的 CPU 网格和贴图。
- CLI 和编辑器共用 `peanut-rtx`、`Probe.ptx`、线性渲染和预览色调映射。当前视口固定 800×600，
  默认 8 SPP、4 跳、种子 42。GPU 回读后上传 Vulkan 纹理，缩放窗口只改变显示大小。
  尚未接入持久累积、增量上传、降噪或 CUDA/Vulkan 互操作。设备异常直接报错，不切换到球体后端。

## 回归检查

`peanut-workspace-check` 只测文档、变换和材质隔离，不要求 RTX。以下实机对照需先生成上述测试场景，
并确保 `reference.rayscene` 尚不存在：

```powershell
xmake run peanut-workspace-check
xmake build peanut-editor-check
$bin = 'build/windows/x64/release'
$data = 'build/editor-fixture'
& "$bin/peanut-assets.exe" compile "$data/double_instance.glb" "$data/reference.rayscene"
& "$bin/peanut-editor-check.exe" "$data/double_instance.glb" "$data/environment.hdr" "$data/reference.rayscene"
```

实机测试以 160×120、4 SPP 比较编辑器导入与离线渲染的线性像素，逐像素核对拾取，
并覆盖复制、独立材质、过期帧拒绝、加载失败、重置视角和带在途任务退出。它不验证 Vulkan 显示像素或工程保存重载。
