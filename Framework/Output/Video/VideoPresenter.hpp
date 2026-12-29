#pragma once

#include "Monitor.hpp"
#include <Common/NonCopy.hpp>
#include <RenderEngine/RenderedFrame.hpp>

#include <functional>
#include <memory>

extern "C" {
#include <libplacebo/swapchain.h>
#include <libplacebo/vulkan.h>
}

namespace heisenberg::renderer {
class PlaceboRenderer;
}

namespace heisenberg::output {
class SwapChain;

// Legacy encoded sources are restricted to verified SDR surfaces. Managed
// video is linear Rec.2020 in PL_HDR_NORM and maps directly to the target.
bool blitPresentationFrame(
    pl_gpu gpu,
    renderer::PlaceboRenderer& blitter,
    pl_tex source,
    const renderer::ColorOutputRequest& selection,
    const pl_swapchain_frame& target,
    std::string* error = nullptr
);

// Presentation adapts managed linear video or a legacy encoded image to the
// verified surface. It never reapplies an OCIO view or runs an effect graph.
class VideoPresenter : public NonCopy {
  public:
    using ResizeCallback = std::function<void(int, int)>;
    using PresentCallback = std::function<void()>;

    // Owner-thread CPU timings. Keep explicit source-read waits separate
    // from swapchain calls, which can block for presentation pacing.
    struct SyncStats {
        uint64_t fullDrains{};
        uint64_t timelineWaits{};
        uint64_t waitNanoseconds{};
        uint64_t acquireNanoseconds{};
        uint64_t submitAndSwapNanoseconds{};
        size_t peakPending{};
    };

    SyncStats syncStats() const;
    bool refreshMonitor(MonitorMode);
    std::string monitorStatus() const;
    VideoPresenter();
    ~VideoPresenter();
    bool initialize(pl_gpu gpu, pl_vulkan vk, std::unique_ptr<SwapChain>, int width, int height);
    bool presentFrame(const renderer::RenderedFrame& encodedFrame, renderer::PlaceboRenderer& blitter);
    void resize(int width, int height);
    void setOnResize(ResizeCallback);
    void setOnPresent(PresentCallback);
    void shutdown();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace heisenberg::output
