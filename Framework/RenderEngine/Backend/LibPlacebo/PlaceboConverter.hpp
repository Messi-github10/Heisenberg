#pragma once

#include <functional>
extern "C" {
#include <libavutil/pixfmt.h>
}
#include <memory>

struct AVFrame;

namespace heisenberg::vulkan {
struct VulkanImageRef;
struct VulkanSyncPoint;
} // namespace heisenberg::vulkan

namespace heisenberg::renderer {
class RenderedFrame;

class PlaceboConverter {
  public:
    PlaceboConverter();
    ~PlaceboConverter();

    void download(const RenderedFrame&, AVFrame& yuv);
    void convert(const AVFrame& rgb, AVFrame& yuv);

    // The consumer borrows both planes in TRANSFER_SRC_OPTIMAL. Its submission
    // waits for both plane transitions and inputReturned, then completes before
    // the callback returns so all three resources can be reused safely.
    using CopyPlanes = std::function<void(
        const vulkan::VulkanImageRef& y,
        const vulkan::VulkanImageRef& uv,
        const vulkan::VulkanSyncPoint& inputReturned
    )>;
    void
    semiPlanar(const RenderedFrame&, int width, int height, AVColorTransferCharacteristic, const CopyPlanes&);
    void nv12(const RenderedFrame&, int width, int height, const CopyPlanes&);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace heisenberg::renderer
