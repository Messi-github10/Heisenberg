# ThreadSystem

应用持有一个 `heisenberg::ThreadManager`，各业务实例共享它的 `JobSystem`。
链接 `HeisenbergFramework` 会传递线程模块依赖。独立测试可以直接链接 `HeisenbergThreadSystem`。

## 线程与预算

- 在管理器所属线程串行调用 `start`、`startThread`、`stopThread` 和 `shutdown`。其他线程可以查询 `snapshot()`，或用启动后取得的 `JobSystem&` 提交任务。外部提交者必须在管理器销毁执行器前退出。
- 默认 Worker 数为逻辑处理器数的一半，向下取整后限制在 1 到 16，检测失败时取 1。显式设置正数 `ThreadConfig::workerOverride` 可以覆盖自动范围。单独构造 `JobSystem` 时才使用 `JobSystemConfig::workers`。
- 专用线程以角色和实例 ID 登记。自然退出的线程保留在快照中，调用 `stopThread(key)` 回收后可复用该键。不要在回收后继续使用返回的线程引用。
- `run` 和 `cleanup` 在同一专用线程执行。`wake` 在请求方执行，须能与启动、退出并发。等待条件应包含停止信号，或使用支持 `stop_token` 的等待接口。

## 提交与回传

```cpp
#include <ThreadSystem/ThreadManager/ThreadManager.hpp>
#include <ThreadSystem/JobSystem/JobSystem.hpp>

int prepare(heisenberg::ThreadManager& manager) {
    heisenberg::JobSubmission job;
    auto output = std::make_shared<int>(0);
    job.output = output;
    job.graph.emplace([output, stop = job.stopToken()] {
        if (!stop.stop_requested())
            *output = 42;
    });
    auto handle = manager.jobs().submit(std::move(job));
    // 仅在允许阻塞的外部线程等待。UI 和 Worker 应使用异步通知。
    auto result = handle.get();
    if (result.error)
        std::rethrow_exception(result.error);
    if (result.status == heisenberg::JobStatus::Succeeded)
        return *output;
    return 0;
}
```

`input` 和 `output` 可持有共享快照和结果。图中任务按值捕获所需对象，避免引用提交方栈变量或移动前的 `job`。仅成功时消费输出，回传后由业务模块检查播放代次。

默认预览、导出、后台分别允许 2、1、1 个在途任务图，共享 64 个等待名额，可通过 `JobSystemConfig` 调整。每类按提交次序准入，队列满且该类无空位时返回 `Rejected`。排队取消会立即释放等待名额。运行中取消为协作式，长任务需自行检查令牌。任务异常优先于取消。

异步通知需同时设置 `post` 和 `onComplete`。`post` 应无异常、非阻塞地将闭包投递给所属线程，调用方需保证队列存活并执行闭包。投递可能来自 Worker、取消方或提交方。投递失败时仍可通过句柄取得结果。不要在 Worker 上等待同一调度器的任务。

## 关闭

1. 关闭外部请求入口，调用 `shutdown(cancelObsolete)`。管理器停止准入后调用该函数，由业务层取消已过期的句柄。
2. 管理器等待已接收的任务结束及通知投递完成。所属线程负责在释放上下文前处理队列中的通知。排空不等待 UI 事件循环执行回调。
3. 管理器先停止并等待解码、渲染和导出线程，再通知驱动线程停止。驱动循环负责排空命令、等待 GPU 完成，并在驱动线程清理资源。
4. 管理器最后销毁执行器。`shutdown()` 返回退出失败的线程快照，单独回收时从 `stopThread()` 返回值读取异常。
