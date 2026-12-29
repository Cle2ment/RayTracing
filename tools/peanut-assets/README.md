# peanut-assets：静态 glTF 资产检查

这是独立的 Rust Stable 命令行工具。它在 CPU 上导入资产、建立场景文档并编译快照，不创建窗口、CUDA 或 Vulkan 上下文。渲染器的默认构建不调用 Cargo。

从仓库根目录运行。需要 Rustup、Stable 工具链和系统链接器；第一次构建需要下载 `Cargo.lock` 中的依赖。生成样本和集成测试另需 Python 3。

```powershell
python -B test/fixtures/instanced-scene/generate.py build/asset-check/fixtures
xmake build peanut-assets
xmake run peanut-assets build/asset-check/fixtures/double_instance.glb
xmake run peanut-assets compile build/asset-check/fixtures/double_instance.glb build/asset-check/double.rayscene
```

若只检查资产，无需配置 Xmake、SDK 或子模块。以下命令直接输出 JSON，适合脚本使用：

```powershell
cargo +stable run --quiet --release --locked --manifest-path tools/peanut-assets/Cargo.toml -- build/asset-check/fixtures/double_instance.glb
cargo +stable test --locked --manifest-path tools/peanut-assets/Cargo.toml
```

成功时输出网格包围盒、顶点和三角形数、材质槽、实例变换、镜像标志及警告。失败时向标准错误报告原因并返回非零退出码。输出是检查摘要，不是可重载工程或 GPU 数据包。自制样本应有 1 份网格、6 个顶点、2 个三角形、2 份材质和 2 个实例。第二个实例的世界变换行列式为 −6。

## 编译场景包

`compile INPUT OUTPUT.rayscene` 从验证通过的文档写出独立的二进制快照。目标必须是新文件；
写入期间文件可见，调用者应等进程成功退出后再读取。包不含源路径、可编辑层级、名称或环境文件，
不能代替工程存档。格式定义见 [RAYSCENE v1](../../docs/scene-packet.md)。

## 约定与边界

- 米制右手系，+Y 朝上，相机沿局部 −Z 观察。列向量，世界变换为父世界矩阵乘局部矩阵。摘要把仿射矩阵的前三行写成 `objectToWorld`，与 [双实例场景样本](../../test/fixtures/instanced-scene/README.md)一致。
- 选择默认场景，未指定则取第一场景；没有场景表时选择所有根。只接受静态三角形列表。支持多图元、带或不带索引的几何、法线、切线、UV0。图元索引重定位到网格顶点数组，其他属性按图元存放。缺属性会报告，不生成替代值；有贴图的材质需要 UV0。
- 读取 glTF 金属度 / 粗糙度材质、五个核心纹理槽和采样器参数。PNG、JPEG 可来自 GLB、Base64 数据 URI 或资产目录内的相对路径。按图像索引共享解码结果；左上角为纹理原点。基色和自发光的 RGB 从 sRGB 转为线性，透明度、法线和其他数据槽保持线性。`texel` 只读指定像素，不执行渲染过滤。
- 不支持动画、蒙皮、形变目标、稀疏几何访问器、必需扩展和网络资源。忽略额外 UV 集与顶点颜色并报告。只读取所选目录中的普通文件，不接受上级路径。入口文件最多 256 MiB，JSON 最多 32 MiB，总缓冲区最多 256 MiB；最多 400 万顶点、400 万三角形。单图最长边 8192，编码与解码各限 64 MiB，解码后的 RGBA 数据总量限 768 MiB。
- `Scene::load` 产生只读资产、可编辑文档与快照。对象 ID 在当前文档内稳定，导入时为源节点号加一，不承诺跨文件稳定。`Scene::edit` 先在副本上执行修改并验证快照；`duplicate` 只复制当前节点，复用网格，材质覆盖按实例保存。`Scene::replace` 在新资产加载成功后才替换原场景。相机参数和环境路径属于文档，检查工具不渲染环境。

索引差分与场景证明的运行方式及适用范围见[验证说明](../../verification/README.md)。
