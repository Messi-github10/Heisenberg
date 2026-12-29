#pragma once

#include <RenderEngine/ColorManagement/Core/ColorConfiguration.hpp>

#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanImage.hpp>

namespace heisenberg::renderer::color {

struct ColorGpuCacheStats {
    uint64_t hits = 0, misses = 0, shaderCompilations = 0, lutUploads = 0, evictions = 0;
    size_t residentPrograms = 0;
};

class ColorGpuPass {
  public:
    explicit ColorGpuPass(vulkan::VulkanImageContext context);
    ~ColorGpuPass();
    ColorGpuPass(const ColorGpuPass&) = delete;
    ColorGpuPass& operator=(const ColorGpuPass&) = delete;

    void setCancellation(std::function<bool()> cancellation);
    ColorGpuCacheStats cacheStats() const;
    vulkan::VulkanSyncPoint execute(
        const GpuProgram& program,
        const vulkan::VulkanImageRef& input,
        const vulkan::VulkanImageRef& output
    );

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace heisenberg::renderer::color
