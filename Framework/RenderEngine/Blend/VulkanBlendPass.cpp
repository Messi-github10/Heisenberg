#include "VulkanBlendPass.hpp"
#include "../FrameGraph.hpp"
#include "../ImageOperatorSystem/Operators/Blend/LayerComposite.hpp"
#include "../RenderHardwareInterface/Driver/VulkanDriver/VulkanInterop.hpp"
#include <ResourceSystem/Runtime/Vulkan/VulkanContext.hpp>
#include <cmath>
#include <mutex>

namespace heisenberg::renderer {
using namespace heisenberg::vulkan;
using effects::AlphaMode;

struct VulkanBlendPass::Impl {
    VulkanImageContext context;
    RenderSession session;
    std::mutex mutex;
    std::function<bool()> cancellation;
    VulkanBlendCacheStats stats;

    explicit Impl(VulkanImageContext c) : context(c) {
        auto nativeContext = VulkanContext::shared();
        auto& shared = *nativeContext;
        if (c.device != VkDevice(shared.device()) || c.queue != VkQueue(shared.graphicsQueue()) ||
            c.queueFamilyIndex != shared.graphicsQueueFamily())
            throw std::invalid_argument("Blend pass requires the platform graphics queue");
    }
    void checkCancellation() const {
        if (cancellation && cancellation()) throw std::runtime_error("Rendering cancelled");
    }
};

VulkanBlendPass::VulkanBlendPass(VulkanImageContext c) : impl_(std::make_unique<Impl>(c)) {}
VulkanBlendPass::~VulkanBlendPass()=default;
void VulkanBlendPass::setCancellation(std::function<bool()> cancellation) {
    std::lock_guard lock(impl_->mutex); impl_->cancellation=std::move(cancellation);
}
VulkanBlendCacheStats VulkanBlendPass::cacheStats() const {
    std::lock_guard lock(impl_->mutex); return impl_->stats;
}
VulkanSyncPoint VulkanBlendPass::execute(const VulkanImageRef& backdrop, const VulkanImageRef& source,
    const VulkanImageRef& output, const VulkanBlendParameters& parameters) {
    std::lock_guard lock(impl_->mutex);
    impl_->checkCancellation();
    const auto& context=impl_->context;
    if (!backdrop.valid() || !source.valid() || !output.valid() || !backdrop.view || !source.view || !output.view
        || output.image==backdrop.image || output.image==source.image
        || backdrop.extent.width!=output.extent.width || backdrop.extent.height!=output.extent.height
        || (!parameters.affine && (source.extent.width!=output.extent.width || source.extent.height!=output.extent.height))
        || !(backdrop.usage&VK_IMAGE_USAGE_SAMPLED_BIT) || !(source.usage&VK_IMAGE_USAGE_SAMPLED_BIT)
        || !(output.usage&VK_IMAGE_USAGE_STORAGE_BIT) || backdrop.layout==VK_IMAGE_LAYOUT_UNDEFINED || source.layout==VK_IMAGE_LAYOUT_UNDEFINED)
        throw std::invalid_argument("VulkanBlendPass needs sampled inputs and a distinct canvas-sized storage output");
    for (const auto* image : {&backdrop,&source,&output}) {
        if (image->vkFormat!=VK_FORMAT_R16G16B16A16_SFLOAT)
            throw std::invalid_argument("VulkanBlendPass requires RGBA16F images");
        if (image->queueFamilyIndex!=VK_QUEUE_FAMILY_IGNORED && image->queueFamilyIndex!=context.queueFamilyIndex)
            throw std::invalid_argument("VulkanBlendPass caller must transfer image queue ownership");
    }
    auto sourceContract=source.contract;
    const bool supportedSourceAlpha=sourceContract.alpha==AlphaMode::straight || sourceContract.alpha==AlphaMode::premultiplied;
    sourceContract.alpha=AlphaMode::straight;
    if (backdrop.contract!=kWorkingImageContract || output.contract!=kWorkingImageContract
        || !supportedSourceAlpha || sourceContract!=kWorkingImageContract)
        throw std::invalid_argument("VulkanBlendPass requires scene-linear AP1 straight-alpha working images (premultiplied source preparation allowed)");
    const int mode=int(parameters.mode);
    if (mode<int(BlendMode::Normal) || mode>int(BlendMode::Add) || !std::isfinite(parameters.opacity)
        || parameters.opacity<0 || parameters.opacity>1)
        throw std::invalid_argument("Invalid blend mode or opacity");
    for (const auto& row : {parameters.sourceX,parameters.sourceY})
        for (float value : row) if (!std::isfinite(value)) throw std::invalid_argument("Invalid blend sampling affine");
    if (backdrop.image==source.image && backdrop.layout!=source.layout)
        throw std::invalid_argument("Aliased blend inputs must use the same layout");
    FrameGraph graph(impl_->session);
    auto read = [&](const VulkanImageRef& ref) {
        return graph.input(rhi::borrowSynchronous(ref,
            {{ref.extent.width,ref.extent.height,1},rhi::Format::RGBA16F,rhi::Usage::Sampled},false),
            {"ACEScg",ref.contract.alpha == AlphaMode::premultiplied
                ? rg::AlphaMode::Premultiplied : rg::AlphaMode::Straight});
    };
    auto base = read(backdrop);
    auto layer = source.image == backdrop.image ? base : read(source);
    auto target = graph.spec(base);
    target.texture.usage = rhi::Usage::Storage;
    auto result = ops::compositeLayer(graph.expansion(),base,layer,target,
        {parameters.sourceX,parameters.sourceY,parameters.opacity,mode,parameters.affine,
         source.contract.alpha == AlphaMode::premultiplied});
    auto done = std::make_shared<VulkanSyncPoint>();
    impl_->checkCancellation();
    graph.renderTo(result,rhi::borrowSynchronous(output,target.texture,true,
        [done](auto point) { *done = point; }));
    auto& stats = impl_->stats;
    stats.shaderCompilations = stats.pipelineCreations = impl_->session.stats().compilations;
    ++stats.dispatches;
    impl_->checkCancellation();
    return *done;
}

} // namespace heisenberg::renderer
