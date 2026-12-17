# MultithreadedRendering

链接 `HeisenbergMultithreadedRendering`，使用命名空间 `heisenberg::MultithreadedRendering`。依赖由 `HeisenbergFramework` 传递。

## 一帧如何执行

1. 业务线程调用 `RenderSnapshotBuilder::build`。已有的不可变合成计划可共享，裸指针计划按值复制。图层参数和输出设置由快照持有，源帧保留只读共享引用。生产者在快照使用期间不能就地改写底层图像。构建失败时检查返回的 `diagnostics`，快照不会保存外部诊断指针。
2. `RenderThread::submit` 向有界队列交付快照和接收函数。播放系统用 `advance(generation, mediaTime)` 更新代次和媒体时钟。媒体时间单位为微秒，与 CPU 耗时用的单调时钟分开。
3. 前端取得槽位后调用 `Planner`。调用方给出有序批次、Pass 和图层。[ParallelRendering](../ParallelRendering/README.md) 根据工作量选择前端直接构建或通过共享 `JobSystem` 分区构建。每个分区独占结果槽位，命令列表按 Pass 分开。工作线程不接触 `DriverApi`。所有任务完成后，前端复核请求状态，并按计划顺序交给 `CommandExecutor`。
4. 每个批次先上传，再依次执行 Pass，最后回读并发布。后端通过 RHI 的同一条 `CommandBufferQueue` 回放。回放结束后归还 CPU 存储，提交和 GPU 完成分别通知前端。当前驱动按批次等待 GPU，前端仍可并行构建后续帧。
5. 已发布的批次全部完成后，前端调用结果接收函数。函数返回后才能复用槽位。取消、过期和中途失败同样等候已发布批次。持有纹理的消费者应保留整个 `FrameOutput`，其中的 `hold` 防止资源被销毁或回池。消费者结束使用后释放引用，并在关闭驱动前归还设备资源。

## 最小示例

下面用一帧演示缓冲区复制。`threads` 是应用已经启动的 `ThreadManager`，`instance` 为该渲染实例独占的编号。应用负责在管理器所属线程串行执行启动和停止。

```cpp
#include <RenderEngine/MultithreadedRendering/RenderThread/RenderThread.hpp>
#include <RenderEngine/MultithreadedRendering/RenderSnapshot/RenderSnapshotBuilder.hpp>

namespace mt = heisenberg::MultithreadedRendering;
namespace hw = heisenberg::RenderHardwareInterface;

mt::RenderThread render(threads, instance);
hw::Buffer src, dst;
render.startFrames([&](const mt::RenderSnapshot&, mt::FrameId) {
    mt::FramePlan plan;
    auto& batch = plan.batches.emplace_back();
    batch.uploads.push_back({src, std::make_shared<hw::Bytes>(64)});
    batch.passes.push_back({1, {
        [=](const auto&, auto& builder, auto) {
            builder.copy(hw::CopyBuffer{src, dst, 64});
        }
    }});
    return plan;
});
render.postSync([&] {
    auto& api = render.driver();
    src = api.createBuffer({64, hw::Usage::CopySrc | hw::Usage::CopyDst});
    dst = api.createBuffer({64, hw::Usage::CopyDst});
    api.submit();
});

heisenberg::renderer::RenderRequest request;
request.blank = true;
auto built = mt::RenderSnapshotBuilder::build(request, 1, 1);
if (built) {
    auto admission = render.submit({built.snapshot, [](mt::FrameCompletion result) {
        // 在前端线程接收。将结果移动到消费队列即可返回。
    }, mt::FrameSource::Export});
    // 仅 Admission::Accepted 会收到回调。
}
```

完成回调中可通过 `render.driver()` 录制资源销毁并提交。应用退出时先 `render.stop()`，再关闭共享管理器。不要在结果回调中等待下一帧。

## 调度和退出

- 默认等待队列容量为 16，最多 3 帧在途，播放逾期容忍时间为 40 毫秒。通过 `FrameConfig` 配置。请求 ID 应唯一，同一时间线帧允许重复渲染。内部的 `FrameId` 同时校验实例、槽位和槽位代次。
- 播放请求到目标时间才可选取，逾期或切换播放代次后失效。拖动和刷新只合并同一目标下可合并的预览请求。导出保持顺序，容量不足返回 `Admission::Full`，调用方保留请求并稍后重试。缓存工作在没有其他可执行请求时启动。
- 接收函数在前端线程执行，每个已接收请求只通知一次。未启动就被淘汰的请求没有帧实例。已启动帧的排队、构建、发布到提交及端到端耗时按预览、导出、缓存分别汇总。没有设备时间戳时 `statistics.gpu` 为空。
- 窗口绑定等控制操作用 `post`，需要确认解绑完成时用 `postSync`。控制队列按先后顺序执行。资源初始化和销毁只能在前端线程通过 `driver()` 录制，并在控制操作结束前提交或取消。
- `stop()` 停止接收，取消预览与缓存，排空已接收导出、控制操作及在途批次。长任务应检查 `stop_token`。从前端请求停止时由外部所有者随后负责回收线程。
- 原预览入口仍通过 `start(clock)` 使用事件循环，兼容头为 `RenderEngine/RenderThread.hpp`。默认构造会为旧调用方创建私有管理器。新帧流水线使用 `startFrames`，推荐注入应用持有的管理器。此阶段不推导渲染图依赖，也不替换现有滤镜图。

