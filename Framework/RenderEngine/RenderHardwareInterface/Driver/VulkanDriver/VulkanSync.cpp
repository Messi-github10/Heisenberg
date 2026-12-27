#include "VulkanSync.hpp"

#include <Resources/ResourceSystem.hpp>

namespace heisenberg::RenderHardwareInterface {

void reportVulkanLoss(const char* operation) {
    resource::applicationResources().reportVulkanLoss(VK_ERROR_DEVICE_LOST, operation);
}

VulkanSync::VulkanSync(VkDevice d) : device(d) {
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
    checkVk(vkCreateSemaphore(device, &info, nullptr, &timeline), "timeline");
}

VulkanSync::~VulkanSync() {
    vkDestroySemaphore(device, timeline, nullptr);
}

void VulkanSync::wait(uint64_t point) {
    VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.semaphoreCount = 1;
    info.pSemaphores = &timeline;
    info.pValues = &point;
    checkVk(vkWaitSemaphores(device, &info, UINT64_MAX), "timeline wait");
}

uint64_t VulkanSync::completed() const {
    uint64_t value{};
    checkVk(vkGetSemaphoreCounterValue(device, timeline, &value), "timeline query");
    return value;
}

VkAccessFlags VulkanSync::access(Access access) {
    switch (access) {
    case Access::TransferRead:
        return VK_ACCESS_TRANSFER_READ_BIT;
    case Access::TransferWrite:
        return VK_ACCESS_TRANSFER_WRITE_BIT;
    case Access::ComputeRead:
        return VK_ACCESS_SHADER_READ_BIT;
    case Access::ComputeWrite:
        return VK_ACCESS_SHADER_WRITE_BIT;
    case Access::ComputeReadWrite:
        return VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    }
    throw std::invalid_argument("Unknown RenderHardwareInterface access");
}

void VulkanSync::barrier(VkCommandBuffer cmd, VkAccessFlags src, VkAccessFlags dst) {
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    vkCmdPipelineBarrier(
        cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &b, 0, nullptr, 0,
        nullptr
    );
}

void VulkanSync::transition(
    VkCommandBuffer cmd,
    VkImage image,
    uint32_t levels,
    VkImageLayout from,
    VkImageLayout to
) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.image = image;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.srcAccessMask = from == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    vkCmdPipelineBarrier(
        cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
        nullptr, 1, &b
    );
}

} // namespace heisenberg::RenderHardwareInterface
