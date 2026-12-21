# RenderGraph

RenderGraph 接收一次渲染所需的资源与 Pass 声明，将它们编译为依赖顺序、资源分配和同步计划。预览和导出使用 `GraphExecutor::executeExternal` 在同一批命令中借入图像、执行各 Pass 并归还图像。独立的并行录制路径可通过 `GraphExecutor::work` 生成任务。

## 基本流程

1. 用 `GraphBuilder` 声明 transient、imported 或 persistent 资源。
2. 通过 `PassBuilder` 声明读写版本、范围、显式依赖、输出和录制回调。
3. 由 `GraphCompiler` 校验定义与依赖、裁剪无效 Pass、计算生命周期并规划瞬态复用。
4. 把 `GraphRequest` 放入 `MultithreadedRendering::FramePlan::graph`。外部资源需附带初始访问状态、就绪信号和可选归还回调。
5. RenderThread 在渲染线程实例化资源和视图、补齐边界屏障，在各 Pass 前后提交同步操作。Pass 录制器通过 `PassContext` 取得已声明的资源。
6. 帧完成后，`FrameOutput::graphOutputs` 提供导出资源、最终状态、完成点和持有句柄。调用方持有输出期间，应保留该输出记录及其 hold。

参数可在每帧直接提供。若图需要 ParallelRendering 的准备结果，可用 `FramePlan::preparation` 生成准备任务，再由 `planGraph` 回调据其结果构造本帧 `GraphRequest`。

## 模块边界

- `GraphBuilder` 与 `DependencyGraph` 描述逻辑图及资源版本。
- `GraphCompiler` 负责验证、裁剪、拓扑排序、生命周期与结构计划缓存。
- `BarrierPlanner` 跟踪资源子区间的访问状态并生成图内及边界转换。
- `GraphResources` 按计划绑定外部资源、资源池借用、别名和图像视图，并管理输出持有和归还。
- `GraphExecutor` 把 Pass 录制工作交给并行录制系统，并在帧交接时归还资源。

结构缓存只保存图结构对应的只读计划，不缓存帧参数、外部句柄、完成信号或回调。

## 当前范围

预览和导出调用 `RenderEngine::renderOutput`。渲染器根据只读 `RenderSnapshot` 选取图层，展开输入色彩转换、片段调色、遮罩、缩放、混合、全局效果和输出色彩转换。需要单独保留工作空间结果的调用方仍可使用 `render` 和 `output`。两种接口共享同一个 `FrameGraph` 实现。

`GraphBuilder::externalOutput` 将单次写入的最终图像绑定到调用方的存储。RHI 平台适配器处理外部图像的就绪信号和归还布局。普通资源绑定只接受同队列已发布的工作或已完成的信号。通过 `PassContext` 取得资源时会检查声明和访问范围。取消未提交的图会归还借用资源，已提交的图会等待本批完成后再报告取消。

一个 `RenderSession` 由一个渲染工作线程持有，跨帧复用计划、临时资源池、程序和 LUT。同一帧内重复调用同一程序时，各节点使用独立的常量缓冲。软件帧上传、硬件解码互操作、呈现和编码前的读回由各自的平台适配器处理，耗时不等同于图内计算耗时。
