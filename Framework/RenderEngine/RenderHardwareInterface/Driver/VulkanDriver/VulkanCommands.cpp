#include "VulkanCommands.hpp"
#include <Platform/Vulkan/VulkanQueueSync.hpp>

namespace heisenberg::RenderHardwareInterface {

VulkanCommands::VulkanCommands(VkDevice d, VkQueue q, uint32_t family)
    : device(d), queue(q), sync(d) {
    VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    info.queueFamilyIndex = family;
    checkVk(vkCreateCommandPool(device, &info, nullptr, &pool), "command pool");
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = pool;
    alloc.commandBufferCount = 1;
    auto result = vkAllocateCommandBuffers(device, &alloc, &cmd);
    if (result != VK_SUCCESS) vkDestroyCommandPool(device, pool, nullptr);
    checkVk(result, "command buffer");
}

VulkanCommands::~VulkanCommands() { vkDestroyCommandPool(device, pool, nullptr); }

void VulkanCommands::begin() {
    waits.clear();
    checkVk(vkResetCommandPool(device, pool, 0), "pool reset");
    VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    checkVk(vkBeginCommandBuffer(cmd, &info), "begin");
}

void VulkanCommands::submit(uint64_t point) {
    checkVk(vkEndCommandBuffer(cmd), "end");
    std::vector<VkSemaphore> semaphores;
    std::vector<uint64_t> values;
    std::vector<VkPipelineStageFlags> stages;
    for (auto [semaphore, value] : waits) {
        semaphores.push_back(semaphore);
        values.push_back(value);
        stages.push_back(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    }
    VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    timeline.waitSemaphoreValueCount = static_cast<uint32_t>(values.size());
    timeline.pWaitSemaphoreValues = values.data();
    timeline.signalSemaphoreValueCount = 1;
    timeline.pSignalSemaphoreValues = &point;
    VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO, &timeline};
    info.waitSemaphoreCount = timeline.waitSemaphoreValueCount;
    info.pWaitSemaphores = semaphores.data();
    info.pWaitDstStageMask = stages.data();
    info.commandBufferCount = 1;
    info.pCommandBuffers = &cmd;
    info.signalSemaphoreCount = 1;
    info.pSignalSemaphores = &sync.timeline;
    checkVk(renderer::synchronizedQueueSubmit(queue, 1, &info, VK_NULL_HANDLE), "queue submit");
    submitted = point;
    sync.wait(point);
    submitted = 0;
}

} // namespace heisenberg::RenderHardwareInterface
