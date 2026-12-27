#include "EncoderSurface.hpp"
#include "FrameAccess.hpp"

#include <RenderEngine/Backend/LibPlacebo/PlaceboConverter.hpp>

#include "NativeSurface.hpp"

#include <Resources/Runtime/Vulkan/VulkanQueueSync.hpp>

#include <algorithm>
#include <cstring>

namespace heisenberg::renderer {
namespace interop {
void Memory::allocate(VkPhysicalDevice gpu, uint64_t adapter, VkMemoryRequirements req, const void* next) {
    resource::Domain local{resource::Kind::Local, adapter};
    auto reservation = resource::applicationResources().reserve({{local, req.size}}, {"Encoder NV12"});
    if (!reservation) {
        throw std::runtime_error("Encoder device memory budget exceeded");
    }
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(gpu, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if (!(req.memoryTypeBits & (1u << i)) ||
            !(props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
            continue;
        }
        VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, next, req.size, i};
        check(vkAllocateMemory(device, &info, nullptr, &handle), "Allocate encoder device memory");
        size = req.size;
        charge = reservation.value.commit(local, size);
        if (!charge) {
            throw std::runtime_error("Cannot account for encoder surface");
        }
        return;
    }
    throw std::runtime_error("No device-local memory for encoder");
}

Slot::~Slot() {
    if (sharedReady) {
        vkDestroySemaphore(device, sharedReady, nullptr);
    }
    if (image) {
        vkDestroyImage(device, image, nullptr);
    }
    if (output) {
        vkDestroyBuffer(device, output, nullptr);
    }
}

void Slot::allocate(std::shared_ptr<VulkanContext> vk, uint64_t adapter, uint64_t bytes, bool cuda) {
    resource::Domain domain{resource::Kind::EncodeSlots};
    auto permit = resource::applicationResources().reserve({{domain, 1}}, {"Encoder NV12"});
    if (!permit || !(encoderSlot = permit.value.commit(domain, 1))) {
        throw std::runtime_error("Encoder input budget exhausted");
    }
    owner = std::move(vk);
    device = bufferMemory.device = imageMemory.device = owner->device();
    if (!cuda) {
        return;
    }

    VkExternalMemoryBufferCreateInfo externalInfo{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
    externalInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.pNext = &externalInfo;
    info.size = bytes;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    check(vkCreateBuffer(device, &info, nullptr, &output), "Create encoder buffer");
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, output, &req);
    VkExportMemoryAllocateInfo exportInfo{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO};
    exportInfo.handleTypes = externalInfo.handleTypes;
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.buffer = output;
    dedicated.pNext = &exportInfo;
    bufferMemory.allocate(owner->physicalDevice(), adapter, req, &dedicated);
    check(vkBindBufferMemory(device, output, bufferMemory.handle, 0), "Bind encoder buffer");
}
} // namespace interop

using interop::check;
using vulkan::VulkanImageRef;

struct EncoderSurface::Impl {
    resource::DeviceLease lease;
    std::shared_ptr<VulkanContext> vk;
    std::unique_ptr<interop::Backend> backend;
    std::vector<std::shared_ptr<interop::Slot>> slots;
    AVBufferRef* frames{};
    VkDevice device{};
    PlaceboConverter converter;
    VkCommandPool commands{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    uint32_t width{}, height{}, pitch{};
    bool cuda{};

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
        check(vkCreateCommandPool(device, &cp, nullptr, &commands), "NV12 commands");
        VkCommandBufferAllocateInfo cb{
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, commands,
            VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1
        };
        check(vkAllocateCommandBuffers(device, &cb, &cmd), "NV12 command buffer");
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(device, &fi, nullptr, &fence), "NV12 fence");
    }

    void copy(const VulkanImageRef& y, const VulkanImageRef& uv, interop::Slot&);
};

void EncoderSurface::Impl::copy(const VulkanImageRef& y, const VulkanImageRef& uv, interop::Slot& slot) {
    check(vkResetCommandPool(device, commands, 0), "Reset NV12 pool");
    check(vkResetFences(device, 1, &fence), "Reset NV12 fence");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(cmd, &begin), "Begin NV12");

    if (cuda) {
        VkBufferMemoryBarrier ownership{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        ownership.buffer = slot.output;
        ownership.size = VK_WHOLE_SIZE;
        if (slot.external) {
            ownership.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
            ownership.dstQueueFamilyIndex = vk->graphicsQueueFamily();
            ownership.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(
                cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1,
                &ownership, 0, nullptr
            );
        }

        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.bufferRowLength = pitch;
        region.imageExtent = {width, height, 1};
        vkCmdCopyImageToBuffer(cmd, y.image, y.layout, slot.output, 1, &region);

        region.bufferOffset = VkDeviceSize(pitch) * height;
        region.bufferRowLength = pitch / 2;
        region.imageExtent = {width / 2, height / 2, 1};
        vkCmdCopyImageToBuffer(cmd, uv.image, uv.layout, slot.output, 1, &region);

        ownership.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        ownership.dstAccessMask = 0;
        ownership.srcQueueFamilyIndex = vk->graphicsQueueFamily();
        ownership.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        vkCmdPipelineBarrier(
            cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 1,
            &ownership, 0, nullptr
        );
    } else {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        barrier.dstQueueFamilyIndex = vk->graphicsQueueFamily();
        barrier.image = slot.image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(
            cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
            1, &barrier
        );

        VkImageCopy region{};
        region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.dstSubresource = {VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1};
        region.extent = {width, height, 1};
        vkCmdCopyImage(cmd, y.image, y.layout, slot.image, barrier.newLayout, 1, &region);

        region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_PLANE_1_BIT;
        region.extent = {width / 2, height / 2, 1};
        vkCmdCopyImage(cmd, uv.image, uv.layout, slot.image, barrier.newLayout, 1, &region);

        barrier.oldLayout = barrier.newLayout;
        barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex = vk->graphicsQueueFamily();
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        barrier.dstAccessMask = 0;
        vkCmdPipelineBarrier(
            cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
            nullptr, 1, &barrier
        );
    }
    check(vkEndCommandBuffer(cmd), "End NV12");

    // Wait on both plane transitions on the GPU, including across queue families.
    const VkSemaphore waits[] = {y.ready.semaphore, uv.ready.semaphore, slot.sharedReady};
    const uint64_t values[] = {y.ready.value, uv.ready.value, 0};
    const VkPipelineStageFlags stages[] = {
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
    };
    VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    timeline.waitSemaphoreValueCount = slot.waitForEncoder() ? 3 : 2;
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
    check(synchronizedQueueSubmit(vk->graphicsQueue(), 1, &submit, fence), "Submit NV12");
    // Finish reading the borrowed libplacebo planes before returning them.
    check(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX), "Wait NV12");
    slot.external = cuda;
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
    s.width = codec.width;
    s.height = codec.height;
    s.pitch = (s.width + 255u) & ~255u;
    s.cuda = name.ends_with("_nvenc");
    if (!s.cuda && !name.ends_with("_amf")) {
        throw std::runtime_error("Unsupported native encoder");
    }
    s.backend = s.cuda ? interop::openCuda(codec, s.vk, adapter) : interop::openAmf(codec, s.vk, adapter);
    codec.hw_frames_ctx = av_hwframe_ctx_alloc(codec.hw_device_ctx);
    if (!codec.hw_frames_ctx) {
        throw std::bad_alloc();
    }
    auto* frames = reinterpret_cast<AVHWFramesContext*>(codec.hw_frames_ctx->data);
    frames->format = codec.pix_fmt;
    frames->sw_format = AV_PIX_FMT_NV12;
    frames->width = codec.width;
    frames->height = codec.height;
    if (av_hwframe_ctx_init(codec.hw_frames_ctx) < 0) {
        throw std::runtime_error("FFmpeg NV12 hardware frames init failed");
    }
    s.frames = av_buffer_ref(codec.hw_frames_ctx);
    if (!s.frames) {
        throw std::bad_alloc();
    }
    s.init();
    s.slots.push_back(s.backend->create(s.pitch, s.height));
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
        s.slots.push_back(s.backend->create(s.pitch, s.height));
        it = std::prev(s.slots.end());
    }
    auto slot = *it;
    s.converter.nv12(input, s.width, s.height, [&](const VulkanImageRef& y, const VulkanImageRef& uv) {
        s.copy(y, uv, *slot);
    });

    std::shared_ptr<AVFrame> frame(av_frame_alloc(), [](AVFrame* f) { av_frame_free(&f); });
    if (!frame) {
        throw std::bad_alloc();
    }
    frame->width = s.width;
    frame->height = s.height;
    frame->format = reinterpret_cast<AVHWFramesContext*>(s.frames->data)->format;
    frame->color_range = AVCOL_RANGE_MPEG;
    frame->colorspace = AVCOL_SPC_BT709;
    frame->color_primaries = AVCOL_PRI_BT709;
    frame->color_trc = AVCOL_TRC_BT709;
    frame->chroma_location = AVCHROMA_LOC_CENTER;
    frame->hw_frames_ctx = av_buffer_ref(s.frames);
    if (!frame->hw_frames_ctx) {
        throw std::bad_alloc();
    }
    slot->attach(*frame, s.pitch);
    using Pin = std::shared_ptr<interop::Slot>;
    auto pin = std::make_unique<Pin>(slot);
    frame->buf[0] = av_buffer_create(
        frame->data[0], s.cuda ? size_t(s.pitch) * s.height * 3 / 2 : 1,
        [](void* p, uint8_t*) { delete static_cast<Pin*>(p); }, pin.get(), AV_BUFFER_FLAG_READONLY
    );
    if (!frame->buf[0]) {
        throw std::bad_alloc();
    }
    pin.release();
    return frame;
}
} // namespace heisenberg::renderer
