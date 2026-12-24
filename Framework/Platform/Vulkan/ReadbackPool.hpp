#pragma once
#include <RenderEngine/RenderedFrame.hpp>
#include <functional>
#include <vector>

struct AVFrame;
namespace heisenberg::renderer {
// One pool per renderer/device lifetime. Submit and collect on its owner.
// The returned immutable view pins coherent storage through CPU conversion.
class ReadbackPool {
public:
    using Ticket = std::function<std::shared_ptr<const AVFrame>()>;
    explicit ReadbackPool(size_t limit) : limit_(limit) {}
    ReadbackPool(const ReadbackPool&) = delete;
    Ticket submit(const RenderedFrame&);

private:
    struct Slot;
    size_t limit_;
    std::vector<std::shared_ptr<Slot>> slots_;
};
} // namespace heisenberg::renderer
