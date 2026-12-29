#include "OcioGpuPipeline.hpp"
#include <RenderEngine/Backend/OpenColorIO/OcioGpuPass.hpp>

namespace heisenberg::renderer::color {
OcioGpuPipeline::OcioGpuPipeline() = default;

OcioGpuPipeline::OcioGpuPipeline(vulkan::VulkanImageContext context, const std::string& id)
    : ColorTransformPipeline(id), gpu_(std::make_unique<ColorGpuPass>(context)) {}

OcioGpuPipeline::~OcioGpuPipeline() = default;

void OcioGpuPipeline::setCancellation(std::function<bool()> cancellation) {
    if (gpu_) {
        gpu_->setCancellation(std::move(cancellation));
    }
}

vulkan::VulkanSyncPoint OcioGpuPipeline::executeSpace(
    const vulkan::VulkanImageRef& input,
    const vulkan::VulkanImageRef& output,
    const std::string& source,
    const std::string& destination,
    std::string* error
) {
    try {
        if (!gpu_) {
            throw std::runtime_error("ColorPipeline has no Vulkan context; CPU is not a GPU fallback");
        }

        auto ready = gpu_->execute(*processor(source, destination).gpuProgramSnapshot(), input, output);

        if (error) {
            error->clear();
        }
        return ready;
    } catch (const std::exception& ex) {
        if (error) {
            *error = ex.what();
        }
        return {};
    }
}

vulkan::VulkanSyncPoint OcioGpuPipeline::executeDisplay(
    const vulkan::VulkanImageRef& input,
    const vulkan::VulkanImageRef& output,
    const std::string& source,
    const std::string& display,
    const std::string& view,
    std::string* error
) {
    try {
        if (!gpu_) {
            throw std::runtime_error("ColorPipeline has no Vulkan context; CPU is not a GPU fallback");
        }

        auto ready =
            gpu_->execute(*displayProcessor(source, display, view).gpuProgramSnapshot(), input, output);

        if (error) {
            error->clear();
        }
        return ready;
    } catch (const std::exception& ex) {
        if (error) {
            *error = ex.what();
        }
        return {};
    }
}

} // namespace heisenberg::renderer::color
