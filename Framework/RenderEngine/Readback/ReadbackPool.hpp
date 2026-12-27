#pragma once
#include <RenderEngine/RenderedFrame.hpp>
#include <functional>
#include <ResourceSystem/Pool/ReadbackPool.hpp>

struct AVFrame;
namespace heisenberg::renderer {
// One pool per renderer/device lifetime. Submit and collect on its owner.
// The returned immutable view pins coherent storage through CPU conversion.
class ReadbackPool {
public:
    using Ticket = std::function<std::shared_ptr<const AVFrame>()>;
    explicit ReadbackPool(size_t limit) : slots_(limit) {}
    ReadbackPool(const ReadbackPool&) = delete;
    Ticket submit(const RenderedFrame&);

private:
    struct Slot;
    resource::gpu::ReadbackPool<Slot> slots_;
};
} // namespace heisenberg::renderer
