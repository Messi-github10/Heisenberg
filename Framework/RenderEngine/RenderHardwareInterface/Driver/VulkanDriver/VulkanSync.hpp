#pragma once

#include <volk.h>

#include <Resources/Interface/Synchronization.hpp>

#include <stdexcept>
#include <string>

namespace heisenberg::RenderHardwareInterface {

void reportVulkanLoss(const char* operation);

inline void checkVk(VkResult result, const char* operation) {
    if (result == VK_ERROR_DEVICE_LOST) {
        reportVulkanLoss(operation);
    }
    if (result != VK_SUCCESS) {
        throw std::runtime_error(std::string(operation) + " failed: " + std::to_string(result));
    }
}

inline void require(bool ok, const char* reason) {
    if (!ok) {
        throw std::invalid_argument(reason);
    }
}

struct VulkanSync {
    explicit VulkanSync(VkDevice device);
    ~VulkanSync();
    VkDevice device;
    VkSemaphore timeline{};
    void wait(uint64_t point);
    uint64_t completed() const;
    static void barrier(
        VkCommandBuffer,
        VkAccessFlags src = VK_ACCESS_MEMORY_WRITE_BIT,
        VkAccessFlags dst = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT
    );
    static VkAccessFlags access(Access);
    static void transition(VkCommandBuffer, VkImage, uint32_t levels, VkImageLayout from, VkImageLayout to);
};

} // namespace heisenberg::RenderHardwareInterface
