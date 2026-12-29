# 实例化场景测试资产

需要 Python 3，仅用标准库。生成时会覆盖输出目录里的同名资产；`--check` 只读，逐文件检查固定字节数、SHA-256 和内容，有缺失或不一致时返回非零。`expected.json` 同时供后续求交、导入和贴图解码测试读取；`--check` 不调用渲染器或导入器。

```powershell
python test/fixtures/instanced-scene/generate.py build/instanced-scene
python test/fixtures/instanced-scene/generate.py build/instanced-scene --check
```

从仓库根目录运行。生成物写入 `build/instanced-scene/`，不需要提交。

| 生成物 | 用途和约定 |
| --- | --- |
| `triangle.json` | 一个逆时针三角形，两个实例共享几何。`objectToWorld` 是行排列的 3×4 仿射矩阵，作用于列向量 `[x,y,z,1]`。射线为 `origin + t * direction`，当前方向均为单位长度。重心按索引顺序存储 `(1-u-v,u,v)`，不是 API 返回的 `(u,v)`。单位尺度的绝对误差阈值、世界坐标、命中 ID 和 miss 均在 `expected.json`。 |
| `double_instance.glb` | 一个 mesh、两个实例节点、两个材质图元；第一个图元有索引，第二个无索引。根节点为恒等变换，另一个 mesh 节点经父平移再施加其局部平移、镜像及非均匀缩放；世界顶点按源顶点顺序列出。第一个材质使用两个嵌入的 2×2 RGB PNG：基色是 sRGB，切线空间法线按线性数据读取。第二个材质是未贴图的线性颜色。 |
| `environment.hdr` | 8×4 经纬环境图，Radiance RGBE，`-Y 4 +X 8`。除一个明显高于 1 的彩色亮点外，背景恒定。 |

贴图和 HDR 的像素坐标从左上角开始，从 0 计数。贴图的采样探针使用像素中心；从 RGB8 到法线，先把通道值映射到 `[0,1]`，再用 `2c-1` 映射到 `[-1,1]`，随后归一化。基色灰块和非中性的偏转法线用来识别对两种贴图误用同一种传递函数；非对称图案同时用来识别翻转。

## 来源与许可

三个资产及其嵌入图像均由本目录中的脚本从自定义顶点、像素和数值生成，没有外部源文件、下载项或第三方素材。生成脚本、文档和生成物均按仓库根目录的 [MIT 许可](../../../LICENSE) 再分发；单独分发时随附该许可及版权声明。
