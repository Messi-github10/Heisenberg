#pragma once

#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include <Resources/ResourceSystem.hpp>

#include <volk.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
}

namespace heisenberg::renderer::interop {
inline void check(VkResult result, const char* message) {
    if (result == VK_ERROR_DEVICE_LOST) {
        resource::applicationResources().reportVulkanLoss(result, message);
    }
    if (result != VK_SUCCESS) {
        throw std::runtime_error(std::string(message) + " (" + std::to_string(result) + ")");
    }
}

struct Memory {
    VkDevice device{};
    VkDeviceMemory handle{};
    VkDeviceSize size{};
    resource::Allocation charge;
    void allocate(VkPhysicalDevice, uint64_t adapter, VkMemoryRequirements, const void* next);

    ~Memory() {
        if (handle) {
            vkFreeMemory(device, handle, nullptr);
        }
    }
};

struct Slot {
    std::shared_ptr<VulkanContext> owner;
    VkDevice device{};
    VkBuffer output{};
    VkImage image{};
    VkSemaphore sharedReady{};

    virtual bool waitForEncoder() const {
        return false;
    }

    resource::Allocation encoderSlot;
    Memory bufferMemory, imageMemory;
    bool external = false;
    virtual ~Slot();
    virtual void attach(AVFrame&, int pitch) = 0;
    void allocate(std::shared_ptr<VulkanContext>, uint64_t adapter, uint64_t bytes, bool cuda);
};

struct Backend {
    virtual ~Backend() = default;
    virtual std::shared_ptr<Slot> create(uint32_t pitch, uint32_t height) = 0;
};

std::unique_ptr<Backend> openCuda(AVCodecContext&, std::shared_ptr<VulkanContext>, uint64_t);
std::unique_ptr<Backend> openAmf(AVCodecContext&, std::shared_ptr<VulkanContext>, uint64_t);
} // namespace heisenberg::renderer::interop
