#pragma once

#include <RenderEngine/RenderedFrame.hpp>

#include <functional>

#include <Resources/Pool/ReadbackPool.hpp>

struct AVFrame;

namespace heisenberg::renderer {
// One pool per renderer/device lifetime. Submit and collect on its owner.
// The returned immutable view pins coherent storage through CPU conversion.
class CpuDownload {
  public:
    using Ticket = std::function<std::shared_ptr<const AVFrame>()>;

    explicit CpuDownload(size_t limit) : slots_(limit) {}

    CpuDownload(const CpuDownload&) = delete;
    Ticket submit(const RenderedFrame&);

  private:
    struct Slot;
    resource::gpu::ReadbackPool<Slot> slots_;
};
} // namespace heisenberg::renderer
