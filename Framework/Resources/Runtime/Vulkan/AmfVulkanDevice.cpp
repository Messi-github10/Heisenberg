#include "AmfVulkanDevice.hpp"

#include <volk.h>

#include <stdexcept>

namespace heisenberg::resource {
std::shared_ptr<VkDevice_T> borrowAmfVulkanDevice(
    const std::shared_ptr<renderer::VulkanContext>& owner,
    const std::vector<const char*>& extensions
) {
    const VkPhysicalDevice physical = owner->physicalDevice();
    uint32_t families{};
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, nullptr);
    const float priority = 1;
    std::vector<VkDeviceQueueCreateInfo> queues(families);
    for (uint32_t i = 0; i < families; ++i) {
        queues[i] = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queues[i].queueFamilyIndex = i;
        queues[i].queueCount = 1;
        queues[i].pQueuePriorities = &priority;
    }
    VkPhysicalDeviceSynchronization2Features sync{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES
    };
    sync.synchronization2 = VK_TRUE;
    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &sync};
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    info.queueCreateInfoCount = families;
    info.pQueueCreateInfos = queues.data();
    VkDevice device{};
    if (vkCreateDevice(physical, &info, nullptr, &device) != VK_SUCCESS) {
        throw std::runtime_error("Cannot create AMF Vulkan device");
    }
    return {device, [owner](VkDevice handle) { vkDestroyDevice(handle, nullptr); }};
}
} // namespace heisenberg::resource
