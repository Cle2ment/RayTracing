# peanut-assets：静态 glTF 资产检查

这是独立的 Rust Stable 命令行工具。它在 CPU 上导入资产、建立场景文档并编译快照，不创建窗口、CUDA 或 Vulkan 上下文。构建 Studio 或 `peanut-cli` 时，Xmake 会通过 Cargo 编译它，并把 `peanut-assets.exe` 放到对应程序旁边。旧球体示例不依赖它。

从仓库根目录运行。需要 Rustup、Stable 工具链和系统链接器；第一次构建需要下载 `Cargo.lock` 中的依赖。生成样本和集成测试另需 Python 3。

```powershell
python -B test/fixtures/instanced-scene/generate.py build/asset-check/fixtures
xmake build peanut-assets
xmake run peanut-assets build/asset-check/fixtures/double_instance.glb
xmake run peanut-assets compile build/asset-check/fixtures/double_instance.glb build/asset-check/double.rayscene
xmake run peanut-assets compile-editor build/asset-check/fixtures/double_instance.glb build/asset-check/editor.rayscene build/asset-check/editor.deps
xmake run peanut-assets verify-deps build/asset-check/fixtures/double_instance.glb build/asset-check/editor.deps
```

若只检查资产，无需配置 Xmake、SDK 或子模块。以下命令直接输出 JSON，适合脚本使用：

```powershell
cargo +stable run --quiet --release --locked --manifest-path tools/peanut-assets/Cargo.toml -- build/asset-check/fixtures/double_instance.glb
cargo +stable test --locked --manifest-path tools/peanut-assets/Cargo.toml
```

成功时输出网格包围盒、顶点和三角形数、材质槽、实例变换、镜像标志及警告。失败时向标准错误报告原因并返回非零退出码。输出是检查摘要，不是可重载工程或 GPU 数据包。自制样本应有 1 份网格、6 个顶点、2 个三角形、2 份材质和 2 个实例。第二个实例的世界变换行列式为 −6。

## 编译场景包

- `compile INPUT OUTPUT.rayscene` 生成 v1，包含渲染所需的几何、材质、图像、实例和相机。
- `compile-editor INPUT OUTPUT.rayscene [OUTPUT.deps]` 生成 v2，另含节点名和父子关系。Studio 指定最后一个参数，将依赖清单和快照传给 C++。清单可省略。
- `verify-deps INPUT MANIFEST` 重新导入原始 glTF 或 GLB，逐字节比较本次导入的依赖清单与已保存的 `PNDEPS01`。一致时返回 0；导入失败、清单不可读或不一致时返回非零。它不写入文件，也不按清单中的路径打开资源。检查范围是源资产和依赖，不包括 `.peanut` 工程或 `.rayscene` 快照本身。
- 两种[快照](../../docs/scene-packet.md)都不保存源路径、环境文件或编辑历史。输出目录必须已存在，目标必须是新文件。写入期间文件可见，请等进程成功退出再读取；清单写入失败时会尝试移除本次创建的快照。

`PNDEPS01` 是 8 字节 ASCII 标识，后接小端 `u32` 条目数。每条依次为小端 `u32` 路径字节数、UTF-8 路径和 32 字节 SHA-256。首项路径为空，表示输入文件；后面是相对输入文件目录的外部缓冲区和图像，按路径升序去重。GLB 内嵌资源和数据 URI 已经包含在主文件中。摘要取自实际导入的字节；同一路径在一次导入中读出不同内容会报错。Studio 用这张表复制和校验[工程资产](../../docs/studio-project.md)。

### 可选的本地编译缓存

反复编译同一个自包含 GLB 或内嵌资源的 glTF 时，可以把 `--cache-dir DIR` 放在清单路径之后。两次运行要用不同的输出文件名。Studio 默认不启用缓存。

```powershell
$inputFile = 'build/asset-check/fixtures/double_instance.glb'
xmake run peanut-assets compile-editor $inputFile build/asset-check/a.rayscene build/asset-check/a.deps --cache-dir build/asset-check/cache
xmake run peanut-assets compile-editor $inputFile build/asset-check/b.rayscene build/asset-check/b.deps --cache-dir build/asset-check/cache
```

只使用自己控制的本地目录。缓存校验能发现意外损坏，不能认证第三方提供的快照。键包含主文件内容、编译器可执行文件和格式标识。命中时仍读取源文件、校验缓存长度和摘要、重新生成清单并写出快照，只跳过解析、图像解码和序列化。实例多、快照小时较有利；快照很大时，读取和校验缓存可能比重新编译更慢。

含外部依赖的输入始终重新导入。即使主文件未变，替换外部纹理也会更新快照和依赖摘要；纹理损坏会使本次导入失败，不会返回旧快照。每个目录有 16 个固定槽，每槽的快照最多 64 MiB。成功写完两个输出后，工具通过同目录硬链接发布缓存，不覆盖旧槽。槽冲突、条目损坏、编译器超过 64 MiB 或文件系统不支持硬链接时，仍可正常编译，原因写入标准错误。缓存不会自动淘汰；持续冲突或有中断留下的 `.pending` 文件时，可改用新的空目录。

## 约定与边界

导入 GLB 时，几何和图像读取器只访问已验证的 BIN 有效范围，不读取填充或后续扩展块。通常直接复用入口文件的内存；若这样会额外保留超过 1 MiB 的容量，则只复制有效数据。此优化不改变文件上限、依赖摘要或缓存启用条件。

对图像列表中连续出现的 `bufferView` 纹理，若每张解码为 RGBA 后至少占 4 MiB，就按图像索引分组，每组最多 4 张。主线程按顺序检查图片头和累计字节预算，再并行解码；结果与错误按原索引处理。URI、小图和只含一张图的分组仍串行解码。并行时多张图的临时缓冲可能同时驻留，见[实测代价](../../docs/performance.md#多张大纹理的解码)。

顶点颜色和 `TEXCOORD_0` 之外的纹理坐标不写入快照，但仍须通过类型、数量、对齐和字节范围检查。导入器直接检查这些属性的浮点分量，跳过交错记录中的其他字段和填充；归一化无符号整数无需转为浮点数。非有限分量仍按属性和顶点索引报错。大文件复现方法见[性能对照](../../docs/performance.md#未使用的顶点属性)。

- 米制右手系，+Y 朝上，相机沿局部 −Z 观察。列向量，世界变换为父世界矩阵乘局部矩阵。摘要把仿射矩阵的前三行写成 `objectToWorld`，与 [双实例场景样本](../../test/fixtures/instanced-scene/README.md)一致。
- 选择默认场景，未指定则取第一场景；没有场景表时选择所有根。只接受静态三角形列表。支持多图元、带或不带索引的几何、法线、切线、UV0。图元索引重定位到网格顶点数组，其他属性按图元存放。缺属性会报告，不生成替代值；有贴图的材质需要 UV0。
- 读取 glTF 金属度 / 粗糙度材质、五个核心纹理槽和采样器参数。PNG、JPEG 可来自 GLB、Base64 数据 URI 或资产目录内的相对路径。按图像索引共享解码结果；左上角为纹理原点。基色和自发光的 RGB 从 sRGB 转为线性，透明度、法线和其他数据槽保持线性。`texel` 只读指定像素，不执行渲染过滤。
- 不支持动画、蒙皮、形变目标、稀疏几何访问器、必需扩展和网络资源。忽略额外 UV 集与顶点颜色并报告。只读取所选目录中的普通文件，不接受上级路径。入口文件最多 256 MiB，JSON 最多 32 MiB，总缓冲区最多 256 MiB；最多 400 万顶点、400 万三角形。单图最长边 8192，编码与解码各限 64 MiB，解码后的 RGBA 数据总量限 768 MiB。
- `Scene::load` 产生只读资产、可编辑文档与快照。对象 ID 在当前文档内稳定，导入时为源节点号加一，不承诺跨文件稳定。`Scene::edit` 先在副本上执行修改并验证快照；`duplicate` 只复制当前节点，复用网格，材质覆盖按实例保存。`Scene::replace` 在新资产加载成功后才替换原场景。相机参数和环境路径属于文档，检查工具不渲染环境。

索引差分与场景证明的运行方式及适用范围见[验证说明](../../verification/README.md)。
