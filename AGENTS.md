# Peanut Studio 与球体示例

## 构建与入口

源码、目录、测试夹具、报告字段和文档按功能或领域对象命名。开发进度只记在任务列表里。

- 从仓库根目录用 Windows x64、MSVC 和 Xmake 构建。[构建说明](README.md#build-from-source)列出 SDK、环境变量和 Xmake 版本。`scripts\Setup.bat` 初始化缺失的子模块，要求 CUDA，构建 Release 版 Studio 和 CLI。
- `xmake build` / `xmake run` 的唯一默认目标是 [Peanut Studio](docs/editor.md)（`peanut-editor`）。[CLI](docs/rtx-diagnostics.md) 用 `xmake build peanut-cli` 构建，产物为 `peanut.exe`。两者共用 `peanut-project`、`peanut-rtx`、`Probe.ptx`、相机和线性渲染路径，支持 HDR 环境与发光三角形。RTX 失败须报告，不能回退到球体示例。
- 旧球体示例用 `xmake build peanut-spheres` / `xmake run peanut-spheres`。只做 CPU 检查时显式选择目标，例如 `xmake f -m debug --rt_cuda=off -y` 后运行 `xmake build peanut-spheres-check`、`xmake run peanut-spheres-check`。Xmake 会保留配置，检查后恢复 `xmake f -m release --rt_cuda=detect -y`。
- GLM、GLFW、stb、Catch2 由 xrepo 管理。修改编译参数或 SDK 后重新构建目标，让 `xmake/clangd.lua` 刷新根目录的 `compile_commands.json`。不要把本机路径写进 `.clangd`，生成的头文件、PTX 和对象文件留在构建目录。
- Peanut 是独立维护的框架，可修改其通用能力。Studio 的编辑器、命令行、工程读写和 RTX 渲染分别在 `src/editor/`、`src/cli/`、`src/project/` 和 `src/rtx/`；与球体示例共用的 GPU 互操作和降噪代码在 `src/gpu/`。发布主仓 gitlink 前确认 Peanut 提交在远端可达。不要给 `git submodule update` 加 `--remote`，也不要改第三方源码。

## Studio：按改动选择验证

- 资产：Rust stable [peanut-assets](tools/peanut-assets/README.md) 是独立 CPU 进程。核对[快照格式](docs/scene-packet.md)和 `PNDEPS01` 清单。`.rayscene` 是渲染快照，不是工程；`compile-editor` 还要保留层级。
- 工程与历史：参照[工程格式和恢复](docs/studio-project.md)。`Workspace` 持有轻量编辑状态，`History` 不复制网格或纹理。实例副本与原始来源同父，稳定 ID 不复用为设备索引。保存须绑定已呈现修订，重关联确认须绑定工程版本与实际观察到的资产摘要。用 `peanut-project-check` 验证迁移、冲突和回滚。
- 界面：Studio 和球体示例共用 `src/ui/` 的 CPUI 前端。变更 CXX 契约后构建两个窗口目标，并运行 `cargo +stable test --locked --manifest-path src/ui/Cargo.toml`。生成头文件留在构建目录。
- 输入与布局：用 `peanut-workspace-check` 测边界，用 `peanut-editor-check` 测真实投影。右拖应让近侧表面随指针移动。顶行优先，显示与拾取共用图像矩形。区分原始坐标锚点、自动构图框和手动视角的冻结基准；复制不能移动已手调的镜头。
- 显示：用 `peanut-display-check` 测真实 GPU。`Display` 必须比 `Preview` 活得久。当前线性帧只读，后台写另一槽。校验文档身份和修订、成功提交显示后，才能一起替换文档、画面和拾取数据。曝光、降噪和传输方式不改变采样。
- 互操作：仅能力不兼容时允许明示回读；CUDA、OptiX 和 Vulkan 错误须检查并报告。资源在途时不得释放，CUDA 和 Vulkan 各自的同步证据不能互相替代。分配或销毁 `VkCUDAInterop` 前确保无在途访问，使用 `OptiXDenoiser` 前先初始化并检查 `IsValid()`。
- 一致性：按[实机回归](docs/editor.md#回归检查)运行 `scripts/test_project.py` 和原快照的 `scripts/test_render.py`。固定设备、相机、分辨率、种子、采样序列与跳数，比较显示变换前的完整线性 RGB，而不是 PNG 或截图。性能对照分开报告首帧、热显示、设备回放和实际窗口输入。
- 共享契约：修改 `InteropProtocol.h`、`ProjectProtocol.h` 或数学模型时同步核对 [Lean 证明、公理审计和差分](verification/README.md)。证明不覆盖完整 I/O、浮点或驱动行为。
- 发行：按[打包说明](docs/distribution.md)验证依赖、许可、干净提交和 ZIP 解压后的运行环境。构建通过不等于有权发布。

## 旧球体示例

球体示例的源码、单测和无窗口工具在 `examples/spheres/`，Studio 测试在 `test/studio/`。以下规则只适用于球体示例：

- `SphereApp.cpp` 负责场景和 CPUI 命令适配；`Renderer` 通过 `IRenderBackend` 调度。修改球体或材质后递增 `Scene::Version`，使 BVH 和设备上传失效，并重置累积。相机平移与射线方向改变分开处理。
- `CUDABackend` 管理互操作，`CUDASession` 负责场景上传、计算和回读。遵守 `OutputDelivered()` 和外部输出状态，不能假定主机输出缓冲可用。GPU 失败时丢弃失败帧，由 `Renderer` 重新从 CPU 首样本开始。`peanut-spheres-readback` 测严格 GPU 路径，不能回退。
- 球体 CPU 路径用 `--rt_sphere_simd=detect` 探测 Zig，`zig` 强制编入 `PN_SPHERE_ZIG`，`cpp` 只构建并行 C++。运行 Zig 内核需要 AVX2 和 FMA；验证时给 `peanut-spheres-golden` 加 `--require-simd` 排除回退。不同后端的 Golden 基准不可混用。
- `CUDARenderer.h` 的 `GPUPacked*` 和 `CUDATypes.cuh` 的 `GPU*` 结构必须同时更新，保留布局断言。球体 20 字节、材质 36 字节、`float3` 12 字节，对齐均为 4 字节；BVH 节点也要逐字段匹配。
- 仅自发光材质照明。在更新路径权重前累加 `contribution * emission`。修改 GGX VNDF、BVH 或阈值时核对 `PathTracerCore.h`、`CPUBackend.cpp`、`CUDARenderer.cuh`、`PathTracer.zig` 和 `Constants.h`，用 `peanut-spheres-check` 跑 Catch2，用 `peanut-spheres-golden` 配合 `scripts/golden/` 验证 CPU 图像。
- 保持现有类名、`m_` 成员、`k` 常量、`GPUPacked` 主机类型、`GPU` 设备类型和 `CUDARenderer_` 接口约定。GLM 实验扩展在包含对应头文件前定义 `GLM_ENABLE_EXPERIMENTAL`。

### 球体示例历史改动

| 主题 | 改动 | PR |
| --- | --- | --- |
| 正确性 | 修复 9 个缺陷 | #13 |
| 资源管理 | `std::vector`、CUDA 错误检查和 RAII、Peanut 内存管理 | #14、#15 |
| 渲染性能 | CUDA 优化、SIMD 缓存和反弹上限 | #16、#17 |
| C++ 规范 | 类型转换、`Constants.h` 和 `noexcept` | #18、#19 |
| 渲染后端 | `IRenderBackend` 抽象和 Peanut 全局状态 | #21、#22 |
| 加速结构 | CPU、SIMD 和 GPU 的 BVH 加速及 OptiX 修复 | #23、#24、#25 |
| 健壮性与维护 | CUDA 错误检查、SIMD 溢出、相机常量和大函数拆分 | #30–#53 |
