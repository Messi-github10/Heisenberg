# 图像算子系统

`HeisenbergImageOperatorSystem` 负责静态注册、准备帧参数、查询输入需求和展开 RenderGraph。调用方在启动时执行一次 `registerBuiltInOperators`，完成注册后可供工作线程并发读取。

| ID（版本 1） | 参数 | 输入顺序 | 展开 |
| --- | --- | --- | --- |
| `color.exposure` | `ev` 在 −32 到 32 之间 | ACEScg 当前帧 | 1 个计算 Pass，0 EV 可旁路 |
| `color.contrast` | `contrast` 在 0 到 4 之间 | ACEScct 当前帧 | 围绕中灰调整对比度，1 可旁路 |
| `color.saturation` | `saturation` 在 0 到 2 之间 | ACEScct 当前帧 | 按 AP1 亮度调整饱和度，1 可旁路 |
| `filter.gaussian_blur` | 整数 `radius` 在 0 到 32 之间，`sigma` 非负，0 表示自动 | ACEScg 当前帧 | 水平和垂直各 1 个 Pass，半径 0 可旁路 |
| `blend.normal` | `opacity` 在 0 到 1 之间，默认 1 | 背景、前景 | 1 个前景覆盖背景的 Pass |
| `temporal.denoise` | `Quality::Final` 或 `Quality::Preview` | 按时间升序排列 | 1 个 Pass，默认五帧，预览三帧 |

内置程序处理单层二维 RGBA16F、直通 Alpha 图像。混合和降噪沿用输入色彩空间。降噪采用二项式加权平均，未做运动补偿。时间线边界处可重复传入同一个图像句柄。零效果只有在源图能满足目标规格、用途和色彩契约时才直接返回输入。

## 构图

1. 通过 `registry.create(id, version)` 创建带默认值的实例。上层填入当帧采样值，调用 `registry.prepare` 得到不可变的 `PreparedOperator`。
2. 调用 `op.requirements(frame)` 查询每个输入端口的帧范围。用 `requiredInputRegion` 将输出区域向上游扩展并裁剪。
3. 输入元数据就绪后，用 `op.resolve(frame, reference)` 获取所需规格。调用方安排格式、颜色和 Alpha 转换。展开前校验完整输入窗口。
4. 各算子共享一个图和同一份 `GraphRequest::parameters`。下例中的 `graph` 是可写的 `GraphBuilder`，`inputs` 已按端口和帧偏移排序。

```cpp
const auto& op = registry.find(frame.id, frame.version);
auto specs = op.resolve(frame, reference);
auto outputs = op.expand(frame, {graph, request.parameters, inputs, specs.outputs});
graph.output(outputs.front()); // 只对需要交付的结果调用
```

展开时写入每个 Pass 的处理尺寸和常量。提交前，后端根据 `pass.descriptor.program` 创建或复用管线，将抽象句柄填入 `request.parameters.at(pass.id).pipeline`。同一图结构可复用编译计划，帧参数和管线不进入计划缓存。完整接线见 [GPU 回读测试](../../../Validation/UnitTests/Framework/RenderHardwareInterface/VulkanDriver/ImageOperatorDeviceTests.cpp)。

## 独立验证

从仓库根目录执行以下命令。首次配置需要 GoogleTest 1.15.2，也可传入 `-DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=<本地源码目录>`。

```sh
cmake -S . -B build-operators -DHEISENBERG_IMAGE_OPERATORS_ONLY=ON -DBUILD_TESTING=ON
cmake --build build-operators --config Debug
ctest --test-dir build-operators -C Debug --output-on-failure
```

独立模式构建图编译、资源规划、抽象句柄、命令录制、算子和可编辑的 `HeisenbergEffectGraph`，可在没有图形 SDK 的环境验证 JSON、端口、参数和环路检测。完整工程另行构建 `HeisenbergImageOperatorPrograms` 和 `HeisenbergImageOperatorDeviceTests`，分别负责后端着色器编译校验和实际设备回读。
