#include "EncoderSurface.hpp"
#include <RenderEngine/Interop/FrameAccess.hpp>

#include <RenderEngine/Backend/LibPlacebo/PlaceboConverter.hpp>

#include <RenderEngine/Interop/TextureTransferRegistry.hpp>
#include <RenderEngine/Interop/FFmpegHardwareBridge.hpp>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
}

#include <Resources/Runtime/Vulkan/VulkanQueueSync.hpp>

#include <algorithm>
#include <cstring>

namespace heisenberg::renderer {
using interop::check;
using vulkan::VulkanImageRef;

struct EncoderSurface::Impl {
    resource::DeviceLease lease;
    std::shared_ptr<VulkanContext> vk;
    std::shared_ptr<interop::ITextureExport> transfer;

    struct Slot {
        resource::Allocation encoderSlot;
        std::shared_ptr<interop::SharedTexture> texture;
    };

    std::vector<std::shared_ptr<Slot>> slots;

    void addSlot() {
        auto slot = std::make_shared<Slot>();
        resource::Domain domain{resource::Kind::EncodeSlots};
        auto permit =
            resource::applicationResources().reserve({{domain, 1}}, {p010 ? "Encoder P010" : "Encoder NV12"});
        if (!permit || !(slot->encoderSlot = permit.value.commit(domain, 1))) {
            throw std::runtime_error("Encoder input budget exhausted");
        }
        slot->texture = transfer->create420(width, height, p010);
        if (!slot->texture) {
            throw std::runtime_error(
                p010 ? "P010 shared input allocation failed" : "NV12 shared input allocation failed"
            );
        }
        slots.push_back(std::move(slot));
    }

    AVBufferRef* frames{};
    VkDevice device{};
    PlaceboConverter converter;
    VkCommandPool commands{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    uint32_t width{}, height{};
    bool p010 = false;
    AVColorTransferCharacteristic transferFunction{};

    ~Impl() {
        av_buffer_unref(&frames);
        if (fence) {
            vkDestroyFence(device, fence, nullptr);
        }
        if (commands) {
            vkDestroyCommandPool(device, commands, nullptr);
        }
    }

    void init() {
        VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cp.queueFamilyIndex = vk->graphicsQueueFamily();
        check(vkCreateCommandPool(device, &cp, nullptr, &commands), "encoder copy commands");
        VkCommandBufferAllocateInfo cb{
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, commands,
            VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1
        };
        check(vkAllocateCommandBuffers(device, &cb, &cmd), "encoder copy command buffer");
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(device, &fi, nullptr, &fence), "encoder copy fence");
    }

    void
    copy(const VulkanImageRef& y, const VulkanImageRef& uv, vulkan::VulkanSyncPoint, interop::SharedTexture&);
};

void EncoderSurface::Impl::copy(
    const VulkanImageRef& y,
    const VulkanImageRef& uv,
    vulkan::VulkanSyncPoint inputReturned,
    interop::SharedTexture& slot
) {
    check(vkResetCommandPool(device, commands, 0), "Reset encoder copy pool");
    check(vkResetFences(device, 1, &fence), "Reset encoder copy fence");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(cmd, &begin), "Begin encoder copy");

    slot.recordCopy(cmd, y, uv, width, height);
    check(vkEndCommandBuffer(cmd), "End encoder copy");

    // The copy fence covers the source layout return and both plane transitions.
    // Only AMF may add a fourth, binary semaphore for surface reuse.
    const VkSemaphore waits[] = {
        y.ready.semaphore, uv.ready.semaphore, inputReturned.semaphore, slot.sharedReady
    };
    const uint64_t values[] = {y.ready.value, uv.ready.value, inputReturned.value, 0};
    const VkPipelineStageFlags stages[] = {
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
    };
    VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    timeline.waitSemaphoreValueCount = slot.needsAcquireWait() ? 4 : 3;
    timeline.pWaitSemaphoreValues = values;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.pNext = &timeline;
    submit.waitSemaphoreCount = timeline.waitSemaphoreValueCount;
    submit.pWaitSemaphores = waits;
    submit.pWaitDstStageMask = stages;
    if (slot.sharedReady) {
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &slot.sharedReady;
    }
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    check(synchronizedQueueSubmit(vk->graphicsQueue(), 1, &submit, fence), "Submit encoder copy");
    // Finish reading the borrowed libplacebo planes before returning them.
    check(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX), "Wait encoder copy");
    slot.copied = true;
}

EncoderSurface::EncoderSurface(AVCodecContext& codec, const std::string& name, uint64_t adapter)
    : impl_(std::make_unique<Impl>()) {
    auto& s = *impl_;
    s.lease = resource::applicationResources().videoDevice(resource::Api::Vulkan).value;
    s.vk = s.lease.context<VulkanContext>();
    if (!s.vk || !s.vk->deviceLuidValid() ||
        std::memcmp(&adapter, s.vk->deviceLuid().data(), sizeof(adapter))) {
        throw std::runtime_error("Hardware encoding requires a shared render/encoder adapter");
    }
    s.device = s.vk->device();
    s.p010 = codec.pix_fmt == AV_PIX_FMT_P010LE;
    s.transferFunction = codec.color_trc;
    s.width = codec.width;
    s.height = codec.height;
    interop::TextureApi target;
    if (name.ends_with("_nvenc")) {
        target = interop::TextureApi::Cuda;
        codec.pix_fmt = AV_PIX_FMT_CUDA;
    } else if (name.ends_with("_amf")) {
        target = interop::TextureApi::Amf;
        codec.pix_fmt = AV_PIX_FMT_AMF_SURFACE;
    } else {
        throw std::runtime_error("Unsupported native encoder");
    }
    s.transfer = interop::TextureTransferRegistry::create<interop::ITextureExport>(
        interop::TextureApi::Vulkan, target, interop::VulkanExportDesc{s.vk}
    );
    if (!s.transfer) {
        throw std::runtime_error("No Vulkan transfer adapter for " + name);
    }
    codec.hw_device_ctx = dynamic_cast<const video_device::HardwareDeviceProvider&>(*s.transfer).refDevice();
    if (!codec.hw_device_ctx) {
        throw std::bad_alloc();
    }
    codec.hw_frames_ctx = av_hwframe_ctx_alloc(codec.hw_device_ctx);
    if (!codec.hw_frames_ctx) {
        throw std::bad_alloc();
    }
    auto* frames = reinterpret_cast<AVHWFramesContext*>(codec.hw_frames_ctx->data);
    frames->format = codec.pix_fmt;
    frames->sw_format = s.p010 ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;
    frames->width = codec.width;
    frames->height = codec.height;
    if (av_hwframe_ctx_init(codec.hw_frames_ctx) < 0) {
        throw std::runtime_error(
            s.p010 ? "FFmpeg P010 hardware frames init failed" : "FFmpeg NV12 hardware frames init failed"
        );
    }
    s.frames = av_buffer_ref(codec.hw_frames_ctx);
    if (!s.frames) {
        throw std::bad_alloc();
    }
    s.init();
    s.addSlot();
}

EncoderSurface::~EncoderSurface() = default;

std::shared_ptr<AVFrame> EncoderSurface::convert(const RenderedFrame& input) {
    auto& s = *impl_;
    if (!s.lease || !input || FrameAccess::deviceContext(input).device != s.device) {
        throw std::runtime_error("Encoder input belongs to a different or retired device");
    }
    const auto image = FrameAccess::image(input);
    if (!image.view || !(image.usage & VK_IMAGE_USAGE_SAMPLED_BIT)) {
        throw std::runtime_error("Encoder input must be a sampleable Vulkan texture");
    }
    // NVENC caches registrations by pointer until codec close. Keep every
    // mapping alive, and reuse only when all queued codec references are gone.
    auto it = std::ranges::find_if(s.slots, [](const auto& slot) { return slot.use_count() == 1; });
    if (it == s.slots.end()) {
        s.addSlot();
        it = std::prev(s.slots.end());
    }
    auto slot = *it;
    s.converter.semiPlanar(
        input, s.width, s.height, s.transferFunction,
        [&](const auto& y, const auto& uv, const auto& returned) { s.copy(y, uv, returned, *slot->texture); }
    );

    std::shared_ptr<AVFrame> frame(av_frame_alloc(), [](AVFrame* f) { av_frame_free(&f); });
    if (!frame) {
        throw std::bad_alloc();
    }
    frame->width = s.width;
    frame->height = s.height;
    frame->format = reinterpret_cast<AVHWFramesContext*>(s.frames->data)->format;
    frame->color_range = AVCOL_RANGE_MPEG;
    frame->colorspace = s.p010 ? AVCOL_SPC_BT2020_NCL : AVCOL_SPC_BT709;
    frame->color_primaries = s.p010 ? AVCOL_PRI_BT2020 : AVCOL_PRI_BT709;
    frame->color_trc = s.transferFunction;
    frame->chroma_location = AVCHROMA_LOC_CENTER;
    frame->hw_frames_ctx = av_buffer_ref(s.frames);
    if (!frame->hw_frames_ctx) {
        throw std::bad_alloc();
    }
    const auto view = slot->texture->nativeView();
    frame->data[0] = view.data;
    frame->data[1] = view.chroma;
    frame->linesize[0] = frame->linesize[1] = view.pitch;
    using Pin = std::shared_ptr<Impl::Slot>;
    auto pin = std::make_unique<Pin>(slot);
    frame->buf[0] = av_buffer_create(
        frame->data[0], view.bytes, [](void* p, uint8_t*) { delete static_cast<Pin*>(p); }, pin.get(),
        AV_BUFFER_FLAG_READONLY
    );
    if (!frame->buf[0]) {
        throw std::bad_alloc();
    }
    pin.release();
    return frame;
}
} // namespace heisenberg::renderer
