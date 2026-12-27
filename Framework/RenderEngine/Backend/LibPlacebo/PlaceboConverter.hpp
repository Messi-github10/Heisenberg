#pragma once

#include <functional>
#include <memory>

struct AVFrame;

namespace heisenberg::vulkan {
struct VulkanImageRef;
}

namespace heisenberg::renderer {
class RenderedFrame;

class PlaceboConverter {
  public:
    PlaceboConverter();
    ~PlaceboConverter();

    void download(const RenderedFrame&, AVFrame& yuv);
    void convert(const AVFrame& rgb, AVFrame& yuv);

    // Both planes are borrowed in TRANSFER_SRC_OPTIMAL for the duration of the call.
    using CopyPlanes = std::function<void(const vulkan::VulkanImageRef& y, const vulkan::VulkanImageRef& uv)>;
    void nv12(const RenderedFrame&, int width, int height, const CopyPlanes&);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace heisenberg::renderer
