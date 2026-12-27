#pragma once

#include "ColorConfiguration.hpp"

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

class ColorPipeline final : public ColorConfiguration {
  public:
    explicit ColorPipeline(vulkan::VulkanImageContext context, const std::string& configId = kConfigId);
    ColorPipeline();
    ~ColorPipeline();
    ColorPipeline(const ColorPipeline&) = delete;
    ColorPipeline& operator=(const ColorPipeline&) = delete;

    void setCancellation(std::function<bool()> cancellation);
    vulkan::VulkanSyncPoint executeSpace(
        const vulkan::VulkanImageRef& input,
        const vulkan::VulkanImageRef& output,
        const std::string& source,
        const std::string& destination,
        std::string* error = nullptr
    );
    vulkan::VulkanSyncPoint executeDisplay(
        const vulkan::VulkanImageRef& input,
        const vulkan::VulkanImageRef& output,
        const std::string& source = kWorkingSpace,
        const std::string& display = kPreviewDisplay,
        const std::string& view = kOutputView,
        std::string* error = nullptr
    );

  private:
    std::unique_ptr<ColorGpuPass> gpu_;
};

} // namespace heisenberg::renderer::color
