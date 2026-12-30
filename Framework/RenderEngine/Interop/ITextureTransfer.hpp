#pragma once

#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include <Resources/ResourceSystem.hpp>

#include <volk.h>

#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanImage.hpp>
#include <functional>
#include <libplacebo/gpu.h>
struct AVFrame;
struct pl_frame;

namespace heisenberg::renderer {
class RenderedFrame;
}

namespace heisenberg::renderer::interop {
struct ITextureTransfer {
    virtual ~ITextureTransfer() = default;
};

struct IPlaneUpload : ITextureTransfer {
    // The uploaded planes are borrowed until the next upload.
    virtual const pl_frame* uploadAvFrame(const AVFrame*) = 0;
};

struct ITextureDownload : ITextureTransfer {
    using Ticket = std::function<std::shared_ptr<const AVFrame>()>;
    virtual Ticket submit(const RenderedFrame&) = 0;
};

struct ITextureImport : ITextureTransfer {
    struct ImportedFrame {
        vulkan::VulkanImageRef image;
        int dxgiFormat{};
        bool gpuCopy{};
        bool temporary{};
    };

    static constexpr size_t poolSize = 6;
    virtual bool importFrame(const AVFrame*, ImportedFrame&) = 0;
    virtual void releaseFrame(const vulkan::VulkanImageRef&, const vulkan::VulkanSyncPoint&) = 0;
};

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

// Borrowed until the shared texture is released. AMF exposes an opaque
// surface handle, CUDA exposes two planes of one pitched device allocation.
struct NativeTextureView {
    uint8_t* data{};
    uint8_t* chroma{};
    int pitch{};
    size_t bytes{};
};

struct SharedTexture {
    std::shared_ptr<VulkanContext> owner;
    VkDevice device{};
    VkBuffer output{};
    VkImage image{};
    VkSemaphore sharedReady{};

    virtual bool needsAcquireWait() const {
        return false;
    }

    Memory memoryAllocation;
    bool copied = false;
    virtual ~SharedTexture();
    virtual void recordCopy(
        VkCommandBuffer,
        const vulkan::VulkanImageRef&,
        const vulkan::VulkanImageRef&,
        uint32_t width,
        uint32_t height
    ) = 0;
    virtual NativeTextureView nativeView() = 0;
    void allocate(std::shared_ptr<VulkanContext>);
};

struct ITextureExport : ITextureTransfer {
    virtual std::shared_ptr<SharedTexture> create420(uint32_t width, uint32_t height, bool p010) = 0;
};
} // namespace heisenberg::renderer::interop
