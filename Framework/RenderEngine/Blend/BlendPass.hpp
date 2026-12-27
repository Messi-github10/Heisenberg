#pragma once

#include <Models/BlendMode.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanImage.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>

namespace heisenberg::renderer {

struct BlendParameters {
    BlendMode mode = BlendMode::Normal;
    float opacity = 1.0f;
    std::array<float, 4> sourceX{1, 0, 0, 0};
    std::array<float, 4> sourceY{0, 1, 0, 0};
    bool affine = false;
};

struct BlendCacheStats {
    uint64_t shaderCompilations = 0;
    uint64_t pipelineCreations = 0;
    uint64_t dispatches = 0;
};

class BlendPass {
  public:
    explicit BlendPass(vulkan::VulkanImageContext context);
    ~BlendPass();

    BlendPass(const BlendPass&) = delete;
    BlendPass& operator=(const BlendPass&) = delete;

    void setCancellation(std::function<bool()> cancellation);
    BlendCacheStats cacheStats() const;

    vulkan::VulkanSyncPoint execute(
        const vulkan::VulkanImageRef& backdrop,
        const vulkan::VulkanImageRef& source,
        const vulkan::VulkanImageRef& output,
        const BlendParameters& parameters = {}
    );

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace heisenberg::renderer
