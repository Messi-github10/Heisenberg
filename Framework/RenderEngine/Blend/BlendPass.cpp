#include "BlendPass.hpp"

#include <RenderEngine/FrameGraph.hpp>
#include <RenderEngine/ImageOperatorSystem/Operators/Blend/LayerComposite.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanInterop.hpp>
#include <Resources/Runtime/Vulkan/VulkanContext.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace heisenberg::renderer {
namespace {

using effects::AlphaMode;
using effects::kWorkingImageContract;
using vulkan::VulkanImageRef;

void validateImage(const VulkanImageRef& image, uint32_t queueFamily) {
    if (!image.valid() || !image.view) {
        throw std::invalid_argument("BlendPass requires a valid image and view");
    }

    if (image.vkFormat != VK_FORMAT_R16G16B16A16_SFLOAT) {
        throw std::invalid_argument("BlendPass requires RGBA16F images");
    }

    if (image.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED && image.queueFamilyIndex != queueFamily) {
        throw std::invalid_argument("Transfer image ownership to the graphics queue before blending");
    }
}

bool canSample(const VulkanImageRef& image) {
    return (image.usage & VK_IMAGE_USAGE_SAMPLED_BIT) && image.layout != VK_IMAGE_LAYOUT_UNDEFINED;
}

bool sameSize(const VulkanImageRef& a, const VulkanImageRef& b) {
    return a.extent.width == b.extent.width && a.extent.height == b.extent.height;
}

void validateImages(
    const VulkanImageRef& backdrop,
    const VulkanImageRef& source,
    const VulkanImageRef& output,
    uint32_t queueFamily,
    bool affine
) {
    validateImage(backdrop, queueFamily);
    validateImage(source, queueFamily);
    validateImage(output, queueFamily);

    if (!canSample(backdrop) || !canSample(source)) {
        throw std::invalid_argument("Blend inputs must be sampleable with defined layouts");
    }

    if (backdrop.image == source.image && backdrop.layout != source.layout) {
        throw std::invalid_argument("Aliased blend inputs must use the same layout");
    }

    if (!(output.usage & VK_IMAGE_USAGE_STORAGE_BIT) || output.image == backdrop.image ||
        output.image == source.image) {
        throw std::invalid_argument("Blend output must be a separate storage image");
    }

    if (!sameSize(backdrop, output) || (!affine && !sameSize(source, output))) {
        throw std::invalid_argument("Only an affine source may differ from the canvas size");
    }

    // The layer operator also accepts a premultiplied source.
    auto sourceContract = source.contract;
    if (sourceContract.alpha == AlphaMode::premultiplied) {
        sourceContract.alpha = AlphaMode::straight;
    }

    if (backdrop.contract != kWorkingImageContract || output.contract != kWorkingImageContract ||
        sourceContract != kWorkingImageContract) {
        throw std::invalid_argument("BlendPass requires scene-linear AP1 working images");
    }
}

void validateParameters(const BlendParameters& parameters) {
    if (parameters.mode < BlendMode::Normal || parameters.mode > BlendMode::Add) {
        throw std::invalid_argument("Invalid blend mode");
    }

    if (!std::isfinite(parameters.opacity) || parameters.opacity < 0 || parameters.opacity > 1) {
        throw std::invalid_argument("Blend opacity must be between 0 and 1");
    }

    const auto finite = [](float value) { return std::isfinite(value); };
    if (!std::ranges::all_of(parameters.sourceX, finite) ||
        !std::ranges::all_of(parameters.sourceY, finite)) {
        throw std::invalid_argument("Blend transform must contain finite values");
    }
}

Image importInput(FrameGraph& graph, const VulkanImageRef& image) {
    const rhi::TextureDescriptor texture{
        {image.extent.width, image.extent.height, 1}, rhi::Format::RGBA16F, rhi::Usage::Sampled
    };
    const auto alpha = image.contract.alpha == AlphaMode::premultiplied ? rg::AlphaMode::Premultiplied
                                                                        : rg::AlphaMode::Straight;

    return graph.input(rhi::borrowSynchronous(image, texture, false), {"ACEScg", alpha});
}

} // namespace

struct BlendPass::Impl {
    explicit Impl(const vulkan::VulkanImageContext& context) : queueFamily(context.queueFamilyIndex) {
        const auto device = VulkanContext::shared();
        if (context.device != VkDevice(device->device()) ||
            context.queue != VkQueue(device->graphicsQueue()) ||
            queueFamily != device->graphicsQueueFamily()) {
            throw std::invalid_argument("BlendPass requires the shared graphics queue");
        }
    }

    void checkCancellation() const {
        if (cancellation && cancellation()) {
            throw std::runtime_error("Rendering cancelled");
        }
    }

    const uint32_t queueFamily;
    RenderSession session;
    std::mutex mutex;
    std::function<bool()> cancellation;
    BlendCacheStats stats;
};

BlendPass::BlendPass(vulkan::VulkanImageContext context) : impl_(std::make_unique<Impl>(context)) {}

BlendPass::~BlendPass() = default;

void BlendPass::setCancellation(std::function<bool()> cancellation) {
    std::lock_guard lock(impl_->mutex);
    impl_->cancellation = std::move(cancellation);
}

BlendCacheStats BlendPass::cacheStats() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->stats;
}

vulkan::VulkanSyncPoint BlendPass::execute(
    const vulkan::VulkanImageRef& backdrop,
    const vulkan::VulkanImageRef& source,
    const vulkan::VulkanImageRef& output,
    const BlendParameters& parameters
) {
    std::lock_guard lock(impl_->mutex);
    impl_->checkCancellation();

    validateImages(backdrop, source, output, impl_->queueFamily, parameters.affine);
    validateParameters(parameters);

    FrameGraph graph(impl_->session);
    const auto base = importInput(graph, backdrop);
    const auto layer = source.image == backdrop.image ? base : importInput(graph, source);

    auto target = graph.spec(base);
    target.texture.usage = rhi::Usage::Storage;

    const ops::LayerParameters blend{
        .sourceX = parameters.sourceX,
        .sourceY = parameters.sourceY,
        .opacity = parameters.opacity,
        .mode = static_cast<int>(parameters.mode),
        .affine = parameters.affine,
        .premultiplied = source.contract.alpha == AlphaMode::premultiplied
    };
    const auto result = ops::compositeLayer(graph.expansion(), base, layer, target, blend);

    impl_->checkCancellation();
    auto done = std::make_shared<vulkan::VulkanSyncPoint>();
    auto destination =
        rhi::borrowSynchronous(output, target.texture, true, [done](auto point) { *done = point; });
    graph.renderTo(result, std::move(destination));

    auto& stats = impl_->stats;
    stats.shaderCompilations = impl_->session.stats().compilations;
    stats.pipelineCreations = stats.shaderCompilations;
    ++stats.dispatches;

    impl_->checkCancellation();
    return *done;
}

} // namespace heisenberg::renderer
