# 渲染引擎迁移与验收

旧渲染模块已移除。项目通过 EffectGraph 描述效果，FrameGraph 将效果展开到 RenderGraph，设备操作由渲染硬件接口和后端驱动执行。下表列出各项职责的实现入口与验证方法。

## 职责与实现

| 职责 | 当前入口与使用方式 | 验证 |
|---|---|---|
| 文档、节点、端口、工厂与图编辑 | [EffectGraph](../Framework/Compositing/EffectGraph/EffectGraph.hpp) 按节点 ID 持有描述，提供 node、nodeAt、indexOf、displayName、输入输出数量、连接、删除、clearLines、clear。修改后下次展开会重新校验。 | EffectGraph 系列及程序节点往返测试 |
| 启停、隐藏、参数与程序热更新 | setEnabled、setVisible 独立生效。禁用时保留参数，只有输入输出契约相同的单入单出节点允许旁路。RenderEngine 同样提供节点开关和类型化参数更新。 | 连续帧启停、隐藏、多端口拒绝、原参数恢复 |
| v1 文件和动态滤镜库 | [EffectManifest](../Framework/Compositing/EffectGraph/EffectManifest.cpp) 读取 compute、multi_pass、readback，保留整数、浮点、布尔、隐藏参数、默认值、范围、偏移、绑定、方向和尺寸约束。 | 11 份文件新旧接受与拒绝结果一致，含新增清单 ID |
| 通用图编译与调度 | [FrameGraph](../Framework/RenderEngine/FrameGraph.cpp) 将文档按节点与输出端口解析到同一张 RenderGraph。复用资源管理、屏障、计划缓存、命令和驱动。 | RenderGraphCore、RenderGraphDevice、直接设备运行及应用渲染 |
| 多遍、多输出、辅助图像和尺寸 | FrameGraph::extension 逐遍写入方向与常量，支持多输出、按参数调整宽高、额外纹理与 512×512 恒等 LUT。 | 测试自定义两遍程序、第二输出、外部与默认 LUT、13×11 输出 |
| 运行时输入输出与帧时间 | [EffectRuntime](../Framework/RenderEngine/FrameGraph.hpp) 支持图像或视频格式声明、port、onFormatChanged、prepare、PTS、时基、帧号与秒数。RenderSession 可查驱动名称与能力。 | 格式不符拒绝、连续帧只通知一次、帧时间采样、运行端口查询 |
| 直通和异步提交 | submitAlias 复用借入图像，submitTo 写入独立目标并返回完成点，renderTo 等待完成。RenderedFrame 与外部租约负责释放和同步。 | 直通零管线编译、只归还一次、独立目标拷贝、异步提交等待及互操作测试 |
| 节点回读 | [GraphExecutor](../Framework/RenderEngine/RenderGraph/GraphExecutor/GraphExecutor.cpp) 在同一次提交中安排读回。EffectRuntime::readback 等待完成后返回字节快照，histogramBins 读取 256 个 uint32。 | 17×19 像素直方图、帧间清零、关闭节点后无过期结果 |
| 像素格式与图像契约 | [ImageFormat](../Framework/Common/ImageFormat.hpp) 提供名称、别名、FFmpeg、平面与分量信息。[平台适配](../Framework/Platform/Vulkan/VulkanPixelFormat.hpp) 负责原生映射。[ImageContract](../Framework/Common/ImageContract.hpp) 保留原色与传递函数。 | YUV420 平面和色度下采样、RGBA16F 双向映射 |
| 可编程色彩处理 | [ColorProgram](../Framework/RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/OperatorPrograms/ColorProgram.cpp) 与 FrameGraph::color 支持动态常量、共享 LUT、RGBA16F 和 RGBA32F。 | 16F → 32F → 16F、带 LUT 的程序更新、取消与回收 |
| 着色器契约 | [ProgramReflection](../Framework/RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/OperatorPrograms/ProgramReflection.cpp) 校验工作组、绑定、资源类型、推送常量和清单声明的格式、访问、块大小及成员偏移。构建继续执行 glslang 和 spirv-val。 | 所有内置程序反射，故意更改绑定、成员偏移与工作组时拒绝 |
| 四个历史滤镜 | [着色器与程序库](../Framework/RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/OperatorPrograms/) 保留曝光、对比度、饱和度、两遍模糊。v1 工程保留历史数值域、采样累加顺序、零半径和低 Alpha 处理。 | 下表为原着色器与新算子的 GPU 读回差分 |

## 验收证据

移除旧模块后，从项目根目录全新配置并构建 Windows Debug 应用、界面及测试，关闭性能分析插桩。全量回归通过 **708/708** 项，独立 CPU 构建通过 **15/15** 项。两组用例有重叠。源码、构建规则和编译命令均不再引用旧模块。

设备与应用用例见 [GPU 程序测试](../Tests/Framework/gpu_program_graph_test.cpp)、[多轨渲染测试](../Tests/Framework/multitrack_renderer_test.cpp)、[图编辑测试](../Tests/Framework/ImageOperatorSystem/EffectGraphTests.cpp) 和 [测试清单](../Tests/Framework/fixtures/effects.json)。

将原四份 GLSL 独立编译为 SPIR-V，以不同 ID 通过新清单执行器加载，在 RTX 5070 Ti 上与内置算子对照。每组参数使用六幅 17×19 的 RGBA16F 输入，覆盖中灰、负值、HDR、透明隐藏色、低 Alpha、边界和非均匀图案。两侧共用新调度器，这项实验隔离了着色器计算差异，未运行整套旧应用。

| 参数 | 比较的通道值 | 最大绝对差 |
|---|---:|---:|
| 曝光 1.75 | 7,752 | 0 |
| 对比度 1.4 | 7,752 | 0 |
| 饱和度 0.6 | 7,752 | 0 |
| 模糊半径 0 | 7,752 | 0 |
| 模糊半径 3，sigma 1.25 | 7,752 | 0 |
| 合计 | 38,760 | 0 |

## 使用和边界

- 旧 v1 项目文件自动启用兼容处理。未标注的对比度与饱和度在原数值域运算，零半径模糊仍按历史规则处理透明色。兼容模式忽略未知参数和隐藏字段。新建的程序化图默认严格校验，使用 setProjectV1(true) 可显式选择历史语义。两种模式都拒绝非有限坐标。
- 内置滤镜无需外置文件。自定义扩展可调用 loadManifest 后构图，或在 Windows 可执行文件旁提供 resources/shaders/shader_manifest.json 及其相对路径下的 SPIR-V。清单应来自受信任的程序资源。新建图保留定义快照，外部插件需要按新接口重新编译。
- 在渲染线程取得 RenderEngine::effectRuntime()，设置格式通知或逐帧参数回调。设置文档后用 setLutImage 或 setExternalInput 绑定 RenderedFrame，传入空帧解除绑定。替换整份图时清空旧绑定和运行结果。异步调用方要保留借入图像至完成点。回读结果对应最近已提交的这份图。
- 完整设备构建使用 Vulkan SDK 中的 SPIRV-Cross 头文件与核心库。EffectGraph、ImageOperatorSystem、FrameGraph 与 RenderGraph 的图处理代码不需要 Vulkan 类型，应用设备接入、图像互操作与 Vulkan 驱动仍使用 Vulkan。
- 没有复刻旧 C++ 指针接口或二进制 ABI。原来只有声明的 onImageProcess 和未接通工厂的 stateful 标签未计为可运行能力。验收覆盖本仓库的调用方和测试样例，第三方任意着色器、全部历史项目和其他设备的逐像素结果仍需各自验证。
