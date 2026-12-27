#include "ColorPipeline.hpp"
#include <RenderEngine/FrameGraph.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanInterop.hpp>
#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include <mutex>

namespace heisenberg::renderer::color {

struct ColorGpuPass::Impl {
    vulkan::VulkanImageContext context;
    std::mutex mutex;
    std::function<bool()> cancellation;
    RenderSession session{kProgramCacheCapacity};

    explicit Impl(vulkan::VulkanImageContext c) : context(c) {
        auto nativeContext = VulkanContext::shared();
        auto& shared = *nativeContext;
        if (c.device != VkDevice(shared.device()) || c.queue != VkQueue(shared.graphicsQueue()) ||
            c.queueFamilyIndex != shared.graphicsQueueFamily()) {
            throw std::invalid_argument("Color pass requires the platform graphics queue");
        }
    }

    void checkCancellation() const {
        if (cancellation && cancellation()) {
            throw std::runtime_error("Cancelled");
        }
    }
};

ColorGpuPass::ColorGpuPass(vulkan::VulkanImageContext c) : impl_(std::make_unique<Impl>(c)) {}

ColorGpuPass::~ColorGpuPass() = default;

void ColorGpuPass::setCancellation(std::function<bool()> cancellation) {
    std::lock_guard lock(impl_->mutex);
    impl_->cancellation = std::move(cancellation);
}

ColorGpuCacheStats ColorGpuPass::cacheStats() const {
    std::lock_guard lock(impl_->mutex);
    auto stats = impl_->session.stats();

    return {
        stats.hits,
        stats.compilations,
        stats.compilations,
        stats.lutUploads,
        stats.evictions,
        impl_->session.programCount()
    };
}

vulkan::VulkanSyncPoint ColorGpuPass::execute(
    const GpuProgram& program,
    const vulkan::VulkanImageRef& input,
    const vulkan::VulkanImageRef& output
) {
    std::lock_guard lock(impl_->mutex);
    const auto& context = impl_->context;
    impl_->checkCancellation();

    if (!input.valid() || !input.view || !output.valid() || !output.view || input.image == output.image ||
        input.extent.width != output.extent.width || input.extent.height != output.extent.height ||
        !(input.usage & VK_IMAGE_USAGE_SAMPLED_BIT) || !(output.usage & VK_IMAGE_USAGE_STORAGE_BIT) ||
        input.layout == VK_IMAGE_LAYOUT_UNDEFINED) {
        throw std::invalid_argument(
            "ColorGpuPass requires distinct, equal-sized sampled input and storage output images with defined input layout"
        );
    }

    if (input.vkFormat != VK_FORMAT_R16G16B16A16_SFLOAT && input.vkFormat != VK_FORMAT_R32G32B32A32_SFLOAT) {
        throw std::invalid_argument(
            "ColorGpuPass input must be unpacked float RGBA; sRGB VkFormats would duplicate transfer decoding"
        );
    }

    for (const auto* ref : {&input, &output}) {
        if (ref->queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
            ref->queueFamilyIndex != context.queueFamilyIndex) {
            throw std::invalid_argument(
                "ColorGpuPass image ownership must be transferred to its queue family by caller"
            );
        }
    }

    auto format = [](VkFormat f) {
        if (f == VK_FORMAT_R16G16B16A16_SFLOAT) {
            return rhi::Format::RGBA16F;
        }
        if (f == VK_FORMAT_R32G32B32A32_SFLOAT) {
            return rhi::Format::RGBA32F;
        }
        throw std::invalid_argument("Color pass output must be RGBA16F or RGBA32F");
    };

    FrameGraph graph(impl_->session);
    const rhi::TextureDescriptor source{
        {input.extent.width, input.extent.height, 1}, format(input.vkFormat), rhi::Usage::Sampled
    };
    auto image = graph.input(rhi::borrowSynchronous(input, source, false), {});
    auto result = graph.color(image, program, {}, format(output.vkFormat), rhi::Usage::Storage);

    auto done = std::make_shared<vulkan::VulkanSyncPoint>();
    auto target = graph.spec(result).texture;
    impl_->checkCancellation();

    graph.renderTo(
        result,
        rhi::borrowSynchronous(output, target, true, [done](auto point) { *done = point; }),
        impl_->cancellation
    );

    return *done;
}

ColorPipeline::ColorPipeline() = default;

ColorPipeline::ColorPipeline(vulkan::VulkanImageContext context, const std::string& id)
    : ColorConfiguration(id), gpu_(std::make_unique<ColorGpuPass>(context)) {}

ColorPipeline::~ColorPipeline() = default;

void ColorPipeline::setCancellation(std::function<bool()> cancellation) {
    if (gpu_) {
        gpu_->setCancellation(std::move(cancellation));
    }
}

vulkan::VulkanSyncPoint ColorPipeline::executeSpace(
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

vulkan::VulkanSyncPoint ColorPipeline::executeDisplay(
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
