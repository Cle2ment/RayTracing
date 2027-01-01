# Studio 的模块边界与资源所有权

## 从构建目标看依赖

编辑器和 CLI 在入口处组合工程与 RTX。两者共用 CPU 场景库；工程读写不需要创建 GPU 会话，RTX 也不编译工程文件。

| 目标 | 负责 | 不负责 |
| --- | --- | --- |
| [`peanut-scene`](../xmake/targets/rtx.lua) | 读取快照和 HDR、构建采样表、计算相机与射线 | 工程格式、窗口、CUDA、PTX |
| [`peanut-project`](../xmake/targets/project.lua) | `Workspace`、工程事务、资源校验、`ProjectScene` 应用编辑并准备视图 | 设备上传、渲染和显示 |
| `peanut-rtx` | 将场景映射到设备，构建加速结构，执行光追并输出线性帧 | 文档历史、保存、呈现 |
| [`peanut-editor` 和 `peanut-cli`](../xmake/targets/studio.lua) | 分别适配窗口交互和命令行，组合上述能力 | 各自再实现一套相机或采样规则 |

`src/rtx/` 同时存放 CPU 数据和设备实现，具体归属以目标的源文件列表为准。
例如，`ScenePacket.h` 只需 `Mesh.h` 中的网格数据，`Project.h` 只需 `RenderSettings.h` 中的渲染选项。
修改这些值类型不应要求调用者构造 `TraceSession`。关闭 CUDA 后仍可运行[工程和编辑器策略测试](editor.md#回归检查)。

## 编辑器与窗口如何协作

[Editor.cpp](../src/editor/Editor.cpp) 把 Peanut 的窗口回调、文件对话框和 `Display` 接到
[EditorController](../src/editor/EditorController.h)。控制器负责打开、重关联、保存、替换确认和预览调度。
它通过 `EditorHost` 请求用户选择或提交画面，不读取窗口输入，也不持有窗口或纹理句柄。

一次交互的顺序是：

1. `Update()` 处理已完成的保存、排队的文件拖放和预览结果。`BeginFrame()` 随后更新保存、拾取和撤销等命令的可用性。
2. 前端读取 [EditorState](../src/editor/EditorState.h) 和只读的 `Workspace`。选择、复制、重命名、变换和材质修改走
   [EditorEdits](../src/editor/EditorEdits.cpp)。连续输入使用同一手势标识，控件失焦或消失时结束分组。一次写入失败会撤回整组改动；如果之前的值已经影响场景，还要请求完整预览。不要跨复制、撤销或文档替换保留实例指针。
3. `Apply()` 处理撤销、拾取、画面更新和文件命令。控制器对比交互前后的设置：相机、环境、输出尺寸或采样参数改变时重新追踪；只改曝光、降噪或传输方式时复用当前线性帧。重命名进入历史，但不触发渲染。

`Application` 持有编辑器层，`AttachEditor` 只返回借用引用。窗口和设备销毁前，编辑器须先解绑输入、释放界面纹理。
初始化时先创建显示槽，再构造控制器。`EditorHost::Present` 同步提交候选帧，失败时须抛出异常并保留旧画面。
`Preview` 接受候选后，控制器才绑定新文档。销毁时先让控制器内的预览线程退出，再释放显示槽。

窗口只使用 [CPUI](../src/ui/Cargo.toml) 绘制控件。Studio 和球体示例各有独立的窗口状态，复用同一条合成路径：

- [WindowUI](../src/ui/WindowUI.cpp) 收集 GLFW 键鼠、文本和焦点事件。它保留窗口的用户指针给文档拖放与关闭回调使用。
  拾取和相机捕获按鼠标按下时的位置判断，不随同一轮事件中后续的光标移动改变。
- [CXX 契约](../src/ui/src/lib.rs) 只传递本帧的值、可见层级行、命令和像素视图。Rust 不接收工作区指针或设备句柄。
  [场景树](../src/editor/PanelsOutliner.cpp) 按文档缓存展开状态。层级行向量在绘制期间交给 Rust，返回后仍归窗口所有。
- [CPUI 运行时](../src/ui/src/runtime.rs) 用逻辑坐标布局，返回物理像素矩形和命中状态。
  [Panels](../src/editor/Panels.cpp) 按已呈现帧的工程宽高比计算 `FitImage`，绘制和拾取共用该矩形。拾取再映射到实际预览像素，窗口留边不参与拾取。
- Peanut 在同一 Vulkan 交换链上先绘制场景，再按预乘透明度合成 BGRA 界面。界面尺寸和内容都未变时复用已有纹理。
  Rust 像素切片仅在本次上传期间有效；显示槽仍由 `Display` 管理。球体图像翻转 Y，Studio 图像保持顶行优先。

## 保存哪个版本

[DocumentSession](../src/editor/DocumentSession.cpp) 持有历史、保存中的任务和上次成功保存的设置与环境。
窗口层选择路径，控制器将保存函数传给 `DocumentSession`；测试可用受控任务代替文件操作。后台只接收轻量工作区、设置和资源描述，不复制网格或纹理。

例如，在修订 A 发起保存时，`History::BeginSave()` 结束当前手势并记录 A。保存期间开始的手势 B 属于新的一组。
写盘成功后，只有文档身份和资源绑定仍匹配，才能更新保存点。此时 B 仍是未保存的编辑，撤销到 A 才回到已保存状态。
保存失败或取消时不能丢弃当前文档。关闭窗口前先处理进行中的保存，再检查是否仍有改动。
[磁盘事务](studio-project.md) 另行检查工程版本与资源摘要；内存中的检查点不能替代这些检查。

## 何时可以换帧

[PreviewSchedule](../src/editor/PreviewSchedule.h) 只处理请求、修订、合并和失败恢复。调用方传入时钟值，测试无需等待真实时间。
拖动期间保留正在计算的快速帧，只替换队列中的输入，避免连续移动导致一直没有结果。
松开手势可直接请求精修。没有松手事件时，调度器按输入节奏决定空闲期限：连续三个间隔都大于 0 且不超过 34 ms 时等待 70 ms，否则等待 110 ms。期限从最后一次移动起算，只有工作槽和队列都空闲时才开始精修。新一轮手势重新计数。

[Preview](../src/editor/Preview.cpp) 管理工作线程、取消和结果交接。旧任务即使失败也要报告，但不能覆盖新请求。
当前候选帧通过身份检查、显示回调成功后，才一起更新文档、画面和拾取数据。加载失败时保留旧画面；旧文档若仍有待呈现的编辑，就以新修订重试。
只有已呈现的稳定修订可以保存，拾取还需要辅助通道。工程输出尺寸决定相机构图；`PreviewRaster` 按[预览预算](editor.md#操作)计算实际像素数，不改写工程。快速帧不生成辅助通道。

[Display](../src/editor/Display.h) 拥有两块线性显存。`DisplayTargets` 只借出地址和容量，`Frame::deviceOutput` 不转移所有权。
后台只写未发布的槽。两个槽按像素预算分配，不随工程尺寸变化。显示表面和降噪器按需适配预览尺寸，提交新表面失败时保留旧画面。关闭时先让 `Preview` 停止并等待线程退出，再让 `Display` 释放槽。
CUDA 与 Vulkan 的同步各自完成，不能用其中一个替代另一个。诊断时由显示层读回线性字节，调用方决定如何比对或计算摘要。

## 为什么管线用 RAII

[TracePipeline](../src/rtx/TracePipeline.h) 在创建它的线程上持有 CUDA 主上下文引用、OptiX 对象和启动缓冲。
`TraceSession` 组装管线、几何、材质和可复用的工作缓冲。管线先构造、最后析构；
即使 PTX 模块创建失败，已经构造的成员仍会按逆序释放资源并恢复线程上下文。RAII 负责释放顺序，不能替代发射后的同步和错误检查。

[TraceGeometry](../src/rtx/TraceGeometry.h) 借用管线的 OptiX 上下文，持有网格缓冲、网格加速结构（GAS）、实例表和实例加速结构（IAS）。
初始化时只为实例实际引用的网格建立 GAS。同一网格的多个实例共享 GAS，各自保留变换和稠密索引。复制或移动实例时，`UpdateInstances` 只重建 IAS 和实例表。
如果新增的引用没有对应 GAS，更新会报错；调用方须丢弃失败的会话，用完整场景重建。文档的 64 位对象 ID 不直接用作设备索引。

[TraceShading](../src/rtx/TraceShading.h) 按更新条件分开管理三类设备资源：

- `TraceMaterials` 持有材质表、纹理对象、顶点属性和实例覆盖。它负责把内部兜底材质还原为 AOV 中的无材质标记。每条射线使用的材质采样缓冲属于会话工作区。
- `TraceEnvironment` 持有 HDR 采样表。仅旋转环境时复用原表；强度变化时，预览会重新上传按新强度缩放的环境表。
- `TraceEmitters` 持有发光三角形表，在启动前绑定当前指针和数量。移除最后一个光源时，即使缓冲区仍有容量，也要绑定空表。

三者各自统计驻留容量和上传时间。`TraceSession` 依据场景变化决定更新哪些表，汇总统计并组织发射，不接管纹理句柄。

[VkCUDAInterop](../src/gpu/VkCUDAInterop.h) 在构造时取得 Vulkan 设备、队列和队列族，后续提交使用同一组句柄。
`Resources` 把 CUDA 导入对象、Vulkan 缓冲及同步资源放在一起。取消写入时先排空 CUDA 工作；Vulkan 提交仍在途时，延迟释放回调按值保留这组句柄，不访问已经析构的互操作对象。
[交接协议](../src/gpu/InteropProtocol.h) 决定是否允许复制或销毁，资源的作用域不能替代同步证据。

这里不使用全局 GPU 单例：会话的线程、场景缓存和失败恢复范围不同。Studio 只有 RTX 一条渲染路径，失败必须上报，不需要后端选择工厂。
独立球体示例有 CPU 和 CUDA 两种实现，保留 `IRenderBackend`。保存操作只需注入一个函数，无需为它再建一套类层次。
