# RenderCommandSystem

链接 `HeisenbergRenderCommandSystem`，使用命名空间 `heisenberg::RenderCommandSystem`。命令系统在单个 Pass 内按输入顺序执行，Pass 之间的顺序与同步点由上层安排。

## 录制与提交

下面的函数把源缓冲区的前 64 字节复制到目标缓冲区。两个缓冲区应来自同一个 `DriverApi`，并分别具有 `CopySrc` 和 `CopyDst` 用途。

```cpp
#include <RenderEngine/RenderCommandSystem/CommandBuilder/CommandBuilder.hpp>
#include <RenderEngine/RenderCommandSystem/CommandExecutor/CommandExecutor.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverApi.hpp>

namespace rc = heisenberg::RenderCommandSystem;
namespace hw = heisenberg::RenderHardwareInterface;

auto copyPass(hw::DriverApi& api, hw::Buffer src, hw::Buffer dst) {
    rc::CommandList list;
    rc::CommandBuilder builder(list, api.resources(), api.capabilities());
    builder.copy(hw::CopyBuffer{src, dst, 64});
    list.seal();
    rc::CommandExecutor::execute({api, 7}, list);
    return api.submit();
}
```

- 每个工作线程独占自己正在构建的列表。调用 `seal()` 后可通过 `storage()` 只读访问命令、绑定和参数。通过任务完成等同步机制把列表交给录制线程。
- 录制线程调用 `execute({api, passId}, lists)`。执行器先检查所有列表的状态、批次剩余容量和句柄有效性，再依次写入驱动命令流。多个 Pass 可以共用一次 `submit()`。GPU 完成情况以提交返回的完成点为准。
- 列表从追加命令开始持有资源引用，阻止销毁和资源池复用。成功执行后驱动接管，列表进入 `Executed`。放弃录制或封存的列表时调用 `cancel()` 释放引用。执行或取消后可用 `reset()` 保留容量并重新录制。
- 复制支持 `hw::CopyBuffer`、`hw::CopyTexture`、`rc::BufferToTexture` 和 `rc::TextureToBuffer`。图像复制按指定子区域进行，缓冲区与图像之间的复制可指定行跨度。

## 计算调度

创建程序时，调用方需按着色器实际布局填写 `ProgramDescriptor::bindings`、特化后的 `localSize` 和 `pushConstantBytes`。当前接口不做 SPIR-V 反射。

例如工作组大小为 `{4, 1, 1}`、推送常量为 12 字节、槽位 0 为存储缓冲区时，下面的命令会调度两个工作组。着色器需要检查第八个线程是否越界。

```cpp
std::array<uint32_t, 3> params{2, 1, 7};
builder.dispatch(pipeline, {7, 1, 1},
                 {{0, hw::BufferRange{buffer, 0, 32}}},
                 std::as_bytes(std::span(params)));
```

构建器复制绑定和参数，调用方可以立即修改原始数据。同一次 `execute` 内，管线、绑定、缓冲区偏移和长度均相同时复用绑定，每条调度仍使用各自的推送常量。返回的 `ExecutionStats` 记录调度、复制和实际更新绑定的次数。

构建校验失败时，`CommandError` 提供从零开始的命令序号 `index`、字段 `field` 和可选槽位 `slot`，本次命令不会写入列表。现阶段 `draw()` 校验绘制范围后报告图形管线尚未支持。
