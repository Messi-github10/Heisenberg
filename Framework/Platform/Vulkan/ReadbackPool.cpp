#include "ReadbackPool.hpp"
#include <Platform/Vulkan/ReadbackMemory.hpp>
#include "VulkanQueueSync.hpp"
#include <algorithm>
#include <stdexcept>
extern "C" {
#include <libavutil/frame.h>
}

namespace heisenberg::renderer {
namespace {
void check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(operation) + ": " + std::to_string(result));
}
} // namespace
struct ReadbackPool::Slot {
    platform::VulkanImageContext ctx;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    bool pending = false;
    RenderedFrame source;
    AVFrame view{};

    ~Slot() {
        if (pending) vkWaitForFences(ctx.device, 1, &fence, VK_TRUE, UINT64_MAX);
        if (mapped) vkUnmapMemory(ctx.device, memory);
        if (pool) vkDestroyCommandPool(ctx.device, pool, nullptr);
        if (fence) vkDestroyFence(ctx.device, fence, nullptr);
        if (buffer) vkDestroyBuffer(ctx.device, buffer, nullptr);
        if (memory) vkFreeMemory(ctx.device, memory, nullptr);
    }

    void init(platform::VulkanImageContext context, VkExtent2D extent) {
        ctx = context;
        VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        b.size = uint64_t(extent.width) * extent.height * 8;
        b.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        check(vkCreateBuffer(ctx.device, &b, nullptr, &buffer), "create readback buffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(ctx.device, buffer, &req);
        VkPhysicalDeviceMemoryProperties props{};
        vkGetPhysicalDeviceMemoryProperties(ctx.physicalDevice, &props);
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = readbackMemoryType(props, req.memoryTypeBits);
        if (alloc.memoryTypeIndex == UINT32_MAX) throw std::runtime_error("No coherent readback memory");
        check(vkAllocateMemory(ctx.device, &alloc, nullptr, &memory), "allocate readback memory");
        check(vkBindBufferMemory(ctx.device, buffer, memory, 0), "bind readback memory");
        check(vkMapMemory(ctx.device, memory, 0, b.size, 0, &mapped), "map readback memory");
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.queueFamilyIndex = ctx.queueFamilyIndex;
        check(vkCreateCommandPool(ctx.device, &pi, nullptr, &pool), "create readback command pool");
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = pool;
        ai.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(ctx.device, &ai, &cmd), "allocate readback commands");
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(ctx.device, &fi, nullptr, &fence), "create readback fence");
        view.width = extent.width;
        view.height = extent.height;
        view.format = AV_PIX_FMT_RGBAF16;
        view.data[0] = static_cast<uint8_t*>(mapped);
        view.linesize[0] = int(extent.width) * 8;
    }

    void start(const RenderedFrame& input) {
        const auto image = input.image();
        if (pending || image.extent.width != view.width || image.extent.height != view.height ||
            (image.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED && image.queueFamilyIndex != ctx.queueFamilyIndex))
            throw std::runtime_error("Incompatible readback slot");
        check(vkResetFences(ctx.device, 1, &fence), "reset readback fence");
        check(vkResetCommandPool(ctx.device, pool, 0), "reset readback pool");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(cmd, &begin), "begin readback");
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.oldLayout = image.layout;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &barrier);
        VkBufferImageCopy region{};
        region.imageExtent = {image.extent.width, image.extent.height, 1};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        vkCmdCopyImageToBuffer(cmd, image.image, barrier.newLayout, buffer, 1, &region);
        std::swap(barrier.oldLayout, barrier.newLayout);
        std::swap(barrier.srcAccessMask, barrier.dstAccessMask);
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr,
                             1, &barrier);
        check(vkEndCommandBuffer(cmd), "end readback");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        if (image.ready.valid()) {
            timeline.waitSemaphoreValueCount = 1;
            timeline.pWaitSemaphoreValues = &image.ready.value;
            submit.pNext = &timeline;
            submit.waitSemaphoreCount = 1;
            submit.pWaitSemaphores = &image.ready.semaphore;
            submit.pWaitDstStageMask = &stage;
        }
        source = input;
        view.pts = input.position();
        check(synchronizedQueueSubmit(ctx.queue, 1, &submit, fence), "submit readback");
        pending = true;
    }

    void collect() {
        if (!pending) throw std::logic_error("Readback already consumed");
        check(vkWaitForFences(ctx.device, 1, &fence, VK_TRUE, UINT64_MAX), "wait for readback");
        pending = false;
        source = {};
    }
};

ReadbackPool::Ticket ReadbackPool::submit(const RenderedFrame& input) {
    const auto image = input.image();
    if (!image.valid() || image.vkFormat != VK_FORMAT_R16G16B16A16_SFLOAT ||
        !(image.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
        throw std::runtime_error("Expected RGBA16F transfer source");
    auto available = std::ranges::find_if(slots_, [](const auto& slot) { return slot.use_count() == 1; });
    std::shared_ptr<Slot> slot;
    if (available == slots_.end()) {
        if (slots_.size() >= limit_) throw std::runtime_error("No available readback slot");
        slot = std::make_shared<Slot>();
        slot->init(input.readbackContext(), image.extent);
        slots_.push_back(slot);
    } else {
        slot = *available;
        if (slot->ctx.device != input.readbackContext().device) throw std::runtime_error("Readback device changed");
    }
    slot->start(input);
    return [slot] {
        slot->collect();
        return std::shared_ptr<const AVFrame>(slot, &slot->view);
    };
}
} // namespace heisenberg::renderer
