//
// Created by NiceFold on 2026/6/30.
//

#pragma once

#include <vulkan/vulkan.hpp>
#include <Common/NonCopy.hpp>
#include <memory>
#include <vector>
#include <optional>
#include <array>
#include <cstdint>

namespace heisenberg {
namespace resource {
class ResourceBudget;
}
namespace RenderHardwareInterface {
class MemoryAllocator;
}
namespace renderer {

struct QueueAccess;
class VulkanContext : public NonCopy {
    friend QueueAccess& queueAccess(VkQueue);
    friend VkResult synchronizedDeviceWaitIdle(VkDevice);

  public:
    static std::shared_ptr<VulkanContext> shared();
    static VulkanContext& instance(); // compatibility for standalone native clients

    ~VulkanContext();
    VulkanContext(VulkanContext&&) = delete;
    VulkanContext& operator=(VulkanContext&&) = delete;

    /// 第一步：初始化 Volk 加载器
    void initLoader();

    /// 第二步：创建 VkInstance
    void createInstance(bool enableValidation = false);

    /// 第三步：选择物理设备 + 创建 VkDevice
    using Uuid = std::array<uint8_t, 16>;
    void createDevice(std::optional<Uuid> target = {});
    RenderHardwareInterface::MemoryAllocator& allocator(const resource::ResourceBudget* budget = nullptr,
                                                        uint64_t adapter = 0);

    /// 查询 Instance 级函数地址
    PFN_vkGetInstanceProcAddr getInstanceProcAddr() const;

    // -- 资源访问 --
    vk::Instance vkInstance() const;
    vk::PhysicalDevice physicalDevice() const;
    vk::Device device() const;
    uint32_t graphicsQueueFamily() const;
    vk::Queue graphicsQueue() const;

    uint32_t computeQueueFamily() const;
    vk::Queue computeQueue() const;
    bool hasAloneCompute() const;
    std::array<uint8_t, VK_LUID_SIZE> deviceLuid() const;
    bool deviceLuidValid() const;
    // The enabled contract, not a fresh query of what the adapter supports.
    const VkPhysicalDeviceFeatures2* enabledDeviceFeatures() const;
    std::vector<const char*> enabledDeviceExtensions() const;
    uint64_t validationErrorCount() const;
    void retire();

  private:
    VulkanContext();

    std::vector<const char*> requiredInstanceExtensions() const;
    std::vector<const char*> requiredDeviceExtensions() const;
    std::optional<uint32_t> findGraphicsQueueFamily(vk::PhysicalDevice physDev) const;
    std::optional<uint32_t> findAloneCompute(vk::PhysicalDevice physDev) const;

    struct Impl;
    std::shared_ptr<Impl> impl_;
    std::unique_ptr<RenderHardwareInterface::MemoryAllocator> allocator_;
};

} // namespace renderer
} // namespace heisenberg
