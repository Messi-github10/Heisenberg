#include "EncoderSurface.hpp"
#include "FrameAccess.hpp"
#include "NativeSurface.hpp"
#include <ResourceSystem/Runtime/Vulkan/VulkanQueueSync.hpp>
#include <algorithm>
#include <array>
#include <cstring>

namespace heisenberg::renderer {
namespace interop {
void Memory::allocate(VkPhysicalDevice gpu, uint64_t adapter, VkMemoryRequirements req, const void* next) {
    resource::Domain local{resource::Kind::Local, adapter};
    auto reservation = resource::applicationResources().reserve({{local, req.size}}, {"Encoder NV12"});
    if (!reservation) throw std::runtime_error("Encoder device memory budget exceeded");
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(gpu, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if (!(req.memoryTypeBits & (1u << i)) ||
            !(props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) continue;
        VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, next, req.size, i};
        check(vkAllocateMemory(device, &info, nullptr, &handle), "Allocate encoder device memory");
        size = req.size;
        charge = reservation.value.commit(local, size);
        if (!charge) throw std::runtime_error("Cannot account for encoder surface");
        return;
    }
    throw std::runtime_error("No device-local memory for encoder");
}
Slot::~Slot() {
    if (image) vkDestroyImage(device, image, nullptr);
    if (output) vkDestroyBuffer(device, output, nullptr);
}
void Slot::allocate(std::shared_ptr<VulkanContext> vk, uint64_t adapter, uint64_t bytes, bool cuda) {
    resource::Domain domain{resource::Kind::EncodeSlots};
    auto permit = resource::applicationResources().reserve({{domain, 1}}, {"Encoder NV12"});
    if (!permit || !(encoderSlot = permit.value.commit(domain, 1)))
        throw std::runtime_error("Encoder input budget exhausted");
    owner = std::move(vk);
    device = bufferMemory.device = imageMemory.device = owner->device();
    VkExternalMemoryBufferCreateInfo externalInfo{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
    externalInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.pNext = cuda ? &externalInfo : nullptr;
    info.size = bytes;
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    check(vkCreateBuffer(device, &info, nullptr, &output), "Create encoder buffer");
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, output, &req);
    VkExportMemoryAllocateInfo exportInfo{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO};
    exportInfo.handleTypes = externalInfo.handleTypes;
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.buffer = output;
    dedicated.pNext = cuda ? &exportInfo : nullptr;
    bufferMemory.allocate(owner->physicalDevice(), adapter, req, &dedicated);
    check(vkBindBufferMemory(device, output, bufferMemory.handle, 0), "Bind encoder buffer");
}
}
using interop::check;
struct EncoderSurface::Impl {
    resource::DeviceLease lease;
    std::shared_ptr<VulkanContext> vk;
    std::unique_ptr<interop::Backend> backend;
    std::vector<std::shared_ptr<interop::Slot>> slots;
    AVBufferRef* frames{};
    VkDevice device{};
    VkDescriptorSetLayout descriptors{};
    VkDescriptorPool pool{};
    VkDescriptorSet set{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    VkSampler sampler{};
    VkCommandPool commands{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    uint32_t width{}, height{}, pitch{};
    bool cuda{};
    ~Impl() {
        av_buffer_unref(&frames);
        if (fence) vkDestroyFence(device, fence, nullptr);
        if (commands) vkDestroyCommandPool(device, commands, nullptr);
        if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
        if (descriptors) vkDestroyDescriptorSetLayout(device, descriptors, nullptr);
        if (sampler) vkDestroySampler(device, sampler, nullptr);
    }
    void init() {
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        check(vkCreateSampler(device, &si, nullptr, &sampler), "NV12 sampler");
        VkDescriptorSetLayoutBinding bindings[] = {
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT}
        };
        VkDescriptorSetLayoutCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        di.bindingCount = 2;
        di.pBindings = bindings;
        check(vkCreateDescriptorSetLayout(device, &di, nullptr, &descriptors), "NV12 descriptors");
        VkDescriptorPoolSize sizes[] = {{bindings[0].descriptorType, 1}, {bindings[1].descriptorType, 1}};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets = 1;
        pi.poolSizeCount = 2;
        pi.pPoolSizes = sizes;
        check(vkCreateDescriptorPool(device, &pi, nullptr, &pool), "NV12 descriptor pool");
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool, 1, &descriptors};
        check(vkAllocateDescriptorSets(device, &ai, &set), "NV12 descriptor set");
        VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, 12};
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount = li.pushConstantRangeCount = 1;
        li.pSetLayouts = &descriptors;
        li.pPushConstantRanges = &range;
        check(vkCreatePipelineLayout(device, &li, nullptr, &layout), "NV12 layout");
        VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        static constexpr uint32_t nv12Shader[] = {
#include "Nv12.inc"
        };
        shader.codeSize = sizeof(nv12Shader);
        shader.pCode = nv12Shader;
        VkShaderModule module{};
        check(vkCreateShaderModule(device, &shader, nullptr, &module), "NV12 shader");
        VkComputePipelineCreateInfo compute{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        compute.layout = layout;
        compute.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                         VK_SHADER_STAGE_COMPUTE_BIT, module, "main"};
        auto result = vkCreateComputePipelines(device, {}, 1, &compute, nullptr, &pipeline);
        vkDestroyShaderModule(device, module, nullptr);
        check(result, "NV12 compute pipeline");
        VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cp.queueFamilyIndex = vk->graphicsQueueFamily();
        check(vkCreateCommandPool(device, &cp, nullptr, &commands), "NV12 commands");
        VkCommandBufferAllocateInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, commands,
                                         VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        check(vkAllocateCommandBuffers(device, &cb, &cmd), "NV12 command buffer");
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(device, &fi, nullptr, &fence), "NV12 fence");
    }
    void convert(const vulkan::VulkanImageRef&, interop::Slot&);
};

void EncoderSurface::Impl::convert(const vulkan::VulkanImageRef& image, interop::Slot& slot) {
    VkDescriptorImageInfo src{sampler, image.view, image.layout};
    VkDescriptorBufferInfo dst{slot.output, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[] = {
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &src},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &dst}
    };
    vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
    check(vkResetCommandPool(device, commands, 0), "Reset NV12 pool");
    check(vkResetFences(device, 1, &fence), "Reset NV12 fence");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(cmd, &begin), "Begin NV12");
    VkBufferMemoryBarrier ownership{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    ownership.buffer = slot.output;
    ownership.size = VK_WHOLE_SIZE;
    if (slot.external) {
        ownership.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        ownership.dstQueueFamilyIndex = vk->graphicsQueueFamily();
        ownership.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 0, nullptr, 1, &ownership, 0, nullptr);
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
    const uint32_t params[] = {width, height, pitch / 4};
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params), params);
    vkCmdDispatch(cmd, (width+63)/64, (height+15)/16, 1);
    ownership.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    ownership.dstAccessMask = cuda ? 0 : VK_ACCESS_TRANSFER_READ_BIT;
    ownership.srcQueueFamilyIndex = cuda ? vk->graphicsQueueFamily() : VK_QUEUE_FAMILY_IGNORED;
    ownership.dstQueueFamilyIndex = cuda ? VK_QUEUE_FAMILY_EXTERNAL : VK_QUEUE_FAMILY_IGNORED;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         cuda ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 1, &ownership, 0, nullptr);
    if (!cuda) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        barrier.dstQueueFamilyIndex = vk->graphicsQueueFamily();
        barrier.image = slot.image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);
        VkBufferImageCopy planes[2]{};
        planes[0].bufferRowLength = pitch;
        planes[0].imageSubresource = {VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1};
        planes[0].imageExtent = {width, height, 1};
        planes[1].bufferOffset = VkDeviceSize(pitch)*height;
        planes[1].bufferRowLength = pitch/2;
        planes[1].imageSubresource = {VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1};
        planes[1].imageExtent = {width/2, height/2, 1};
        vkCmdCopyBufferToImage(cmd, slot.output, slot.image, barrier.newLayout, 2, planes);
        barrier.oldLayout = barrier.newLayout;
        barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex = vk->graphicsQueueFamily();
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        barrier.dstAccessMask = 0;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);
    }
    check(vkEndCommandBuffer(cmd), "End NV12");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    if (image.ready.valid()) {
        timeline.waitSemaphoreValueCount = 1;
        timeline.pWaitSemaphoreValues = &image.ready.value;
        submit.pNext = &timeline;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &image.ready.semaphore;
        submit.pWaitDstStageMask = &stage;
    }
    check(synchronizedQueueSubmit(vk->graphicsQueue(), 1, &submit, fence), "Submit NV12");
    // FFmpeg's encoder input API has no Vulkan wait semaphore field. Only
    // wait for this conversion, never map the pixels or idle the whole device.
    check(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX), "Wait NV12");
    slot.external = cuda;
}

EncoderSurface::EncoderSurface(AVCodecContext& codec, const std::string& name, uint64_t adapter)
    : impl_(std::make_unique<Impl>()) {
    auto& s = *impl_;
    s.lease = resource::applicationResources().videoDevice(resource::Api::Vulkan).value;
    s.vk = s.lease.context<VulkanContext>();
    if (!s.vk || !s.vk->deviceLuidValid() || std::memcmp(&adapter, s.vk->deviceLuid().data(), sizeof(adapter)))
        throw std::runtime_error("Hardware encoding requires a shared render/encoder adapter");
    s.device = s.vk->device();
    s.width = codec.width;
    s.height = codec.height;
    s.pitch = (s.width + 255u) & ~255u;
    s.cuda = name.ends_with("_nvenc");
    if (!s.cuda && !name.ends_with("_amf")) throw std::runtime_error("Unsupported native encoder");
    s.backend = s.cuda ? interop::openCuda(codec, s.vk, adapter) : interop::openAmf(codec, s.vk, adapter);
    codec.hw_frames_ctx = av_hwframe_ctx_alloc(codec.hw_device_ctx);
    if (!codec.hw_frames_ctx) throw std::bad_alloc();
    auto* frames = reinterpret_cast<AVHWFramesContext*>(codec.hw_frames_ctx->data);
    frames->format = codec.pix_fmt;
    frames->sw_format = AV_PIX_FMT_NV12;
    frames->width = codec.width;
    frames->height = codec.height;
    if (av_hwframe_ctx_init(codec.hw_frames_ctx) < 0) throw std::runtime_error("FFmpeg NV12 hardware frames init failed");
    s.frames = av_buffer_ref(codec.hw_frames_ctx);
    if (!s.frames) throw std::bad_alloc();
    s.init();
    s.slots.push_back(s.backend->create(s.pitch, s.height));
}
EncoderSurface::~EncoderSurface() = default;

std::shared_ptr<AVFrame> EncoderSurface::convert(const RenderedFrame& input) {
    auto& s = *impl_;
    if (!s.lease || !input || FrameAccess::deviceContext(input).device != s.device)
        throw std::runtime_error("Encoder input belongs to a different or retired device");
    const auto image = FrameAccess::image(input);
    if (!image.view || !(image.usage & VK_IMAGE_USAGE_SAMPLED_BIT))
        throw std::runtime_error("Encoder input must be a sampleable Vulkan texture");
    // NVENC caches registrations by pointer until codec close. Keep every
    // mapping alive, and reuse only when all queued codec references are gone.
    auto it = std::ranges::find_if(s.slots, [](const auto& slot) { return slot.use_count() == 1; });
    if (it == s.slots.end()) {
        s.slots.push_back(s.backend->create(s.pitch, s.height));
        it = std::prev(s.slots.end());
    }
    auto slot = *it;
    s.convert(image, *slot);
    std::shared_ptr<AVFrame> frame(av_frame_alloc(), [](AVFrame* f) { av_frame_free(&f); });
    if (!frame) throw std::bad_alloc();
    frame->width = s.width;
    frame->height = s.height;
    frame->format = s.cuda ? AV_PIX_FMT_CUDA : AV_PIX_FMT_D3D11;
    frame->color_range = AVCOL_RANGE_MPEG;
    frame->colorspace = AVCOL_SPC_BT709;
    frame->color_primaries = AVCOL_PRI_BT709;
    frame->color_trc = AVCOL_TRC_BT709;
    frame->chroma_location = AVCHROMA_LOC_CENTER;
    frame->hw_frames_ctx = av_buffer_ref(s.frames);
    if (!frame->hw_frames_ctx) throw std::bad_alloc();
    slot->attach(*frame, s.pitch);
    using Pin = std::shared_ptr<interop::Slot>;
    auto pin = std::make_unique<Pin>(slot);
    frame->buf[0] = av_buffer_create(frame->data[0], s.cuda ? size_t(s.pitch)*s.height*3/2 : 1,
        [](void* p, uint8_t*) { delete static_cast<Pin*>(p); }, pin.get(), AV_BUFFER_FLAG_READONLY);
    if (!frame->buf[0]) throw std::bad_alloc();
    pin.release();
    return frame;
}
}
