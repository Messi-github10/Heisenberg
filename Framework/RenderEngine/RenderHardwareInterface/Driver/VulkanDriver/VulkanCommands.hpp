#pragma once

#include "VulkanSync.hpp"

#include <map>

namespace heisenberg::RenderHardwareInterface {

struct VulkanCommands {
    VulkanCommands(VkDevice, VkQueue, uint32_t family);
    ~VulkanCommands();
    void begin();
    void submit(uint64_t point);
    VkDevice device;
    VkQueue queue;
    VulkanSync sync;
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    std::map<VkSemaphore, uint64_t> waits;
    uint64_t submitted = 0;
};

} // namespace heisenberg::RenderHardwareInterface
