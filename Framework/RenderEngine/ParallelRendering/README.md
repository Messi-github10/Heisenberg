# ParallelRendering

链接 `HeisenbergParallelRendering`，使用命名空间 `heisenberg::ParallelRendering`。通过 [MultithreadedRendering](../MultithreadedRendering/README.md) 的 `RenderThread::startFrames` 使用时已包含该依赖。

## 从帧计划发起构建

在 `Planner` 返回的 `FramePlan` 中，按 GPU 执行顺序提供批次、Pass 和工作项。每个 `LayerWork` 可指定快照中的图层下标、相对 CPU 成本、算子描述、准备函数与录制函数。没有关联图层的工作项也可用于整帧处理。

下面的函数为测试着色器构建一次计算。调用方已创建计算管线和支持存储访问的缓冲区。处理范围为四个元素，管线使用 12 字节推送常量。

```cpp
#include <RenderEngine/MultithreadedRendering/RenderThread/RenderThread.hpp>
#include <array>
#include <span>

namespace mt = heisenberg::MultithreadedRendering;
namespace pr = heisenberg::ParallelRendering;
namespace hw = heisenberg::RenderHardwareInterface;

mt::FramePlan makePlan(hw::Pipeline pipeline, hw::Buffer buffer) {
    pr::LayerWork scale;
    scale.operation = {"scale", {{0, hw::BindingType::StorageBuffer}}};
    scale.bindings = {pipeline, {{0, hw::BufferRange{buffer, 0, 16}}}};
    scale.evaluate = [](const auto&, pr::PreparedLayer& out, std::stop_token) {
        std::array<uint32_t, 3> parameters{2, 1, 4};
        auto bytes = std::as_bytes(std::span(parameters));
        out.parameters.assign(bytes.begin(), bytes.end());
        out.output = {4, 1, 1};
    };
    mt::FramePlan plan;
    plan.batches.emplace_back().passes.push_back({1, {}, {scale}});
    return plan;
}
```

- 如果设置了 `layer`，准备阶段使用快照的片段局部帧号采样外观，计算混合模式以及从画布到源图像的逆变换。与旧渲染器共用 `PreparedClipAppearance` 和 `layerGeometry`。同一个不可变合成计划可以复用已验证的采样器。只有渲染线程更新缓存。
- `evaluate` 在采样之后执行。它可以写入本项的参数、输入输出尺寸和诊断信息。`PassRequirements` 从算子声明和求值结果提取资源需求。计算图像端口须声明槽位与读写方式。未指定尺寸时，读取端口使用输入尺寸，写入及读写端口使用输出尺寸。
- 省略 `record` 时按已解析管线和绑定生成一次计算调度。自定义 `record` 时使用 `CommandBuildContext::builder` 生成计算或复制命令。回调可以在不同工作线程上同时运行，应只写自己的结果区，长任务检查停止令牌。捕获对象应保持有效到任务结束。
- 旧接口 `PassPlan::layers` 保留在工作线程执行，避免阻塞前端控制队列。一个 Pass 同时提供两种接口时，先执行 `layers` 再执行 `work`。

## 两种绑定时机

**已知绑定**时，每个分区独立完成准备后就能构建局部列表。不同分区之间无需等待准备阶段全部结束。

**本帧内解析绑定**时，设置 `FramePlan::resolve`。所有准备任务汇合后，渲染线程调用一次该函数。第一个参数为按计划排序的只读 `PreparedLayer` 数组，第二个参数为一一对应的可写 `CommandBindings` 数组。可根据各项的 `requirements` 分配或选取资源，再填入管线和描述符。回调返回后再次检查帧实例和播放代次，仍有效时启动命令构建。回调若使用 `driver()` 录制资源初始化，需要自行提交或取消该批次。

分区内每跨过一个 Pass 就封存一张列表。各分区完成后，前端按结果槽位与 Pass 在计划中的位置汇总，允许不同批次重复使用同一个 Pass 标识。取消或构建失败的帧不会发布局部列表。CPU 任务图不推导 GPU 资源依赖和屏障。

## 分区调优

`FramePlan::policy` 控制粒度。默认串行阈值和目标分区成本均为 4，最多划分 16 个分区。成本是相对值，按工作项基础成本、图层准备和算子端口估算。低于或等于阈值或只有一个 Worker 时，新接口在前端运行相同的准备和构建逻辑。其余情况按连续区间切分，分区数受 Worker 预算、工作项数和配置上限约束。这些默认值可按实际素材和算子耗时调整。
