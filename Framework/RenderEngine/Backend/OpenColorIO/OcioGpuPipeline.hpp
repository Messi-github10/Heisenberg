#pragma once

#include <RenderEngine/ColorManagement/Core/ColorPipeline.hpp>

#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanImage.hpp>

namespace heisenberg::renderer::color {

class ColorGpuPass;

class OcioGpuPipeline final : public ColorTransformPipeline {
  public:
    explicit OcioGpuPipeline(vulkan::VulkanImageContext context, const std::string& configId = kConfigId);
    OcioGpuPipeline();
    ~OcioGpuPipeline();
    OcioGpuPipeline(const OcioGpuPipeline&) = delete;
    OcioGpuPipeline& operator=(const OcioGpuPipeline&) = delete;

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
