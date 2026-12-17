# RenderGraph

RenderGraph 接收一次渲染所需的资源与 Pass 声明，将它们编译为依赖顺序、资源分配和同步计划，再交给 MultithreadedRendering 录制并提交。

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

当前版本通过 RHI 的单队列执行，保留既有 FilterGraph 和手工 FramePlan 路径。RenderGraph 可以按需接入新路径，现有算子尚未整体迁移。外部输入支持同一 Driver 队列中已发布的前序工作，或已经完成的信号。尚未完成的外部队列信号会被拒绝，需由上游先完成跨队列同步。Pass 的资源访问应经由 `PassContext` 声明接口取得，才能进行声明与范围校验。
