#include "TextureTransferRegistry.hpp"
#include <cstring>

namespace heisenberg::renderer {
namespace interop {
void Memory::allocate(VkPhysicalDevice gpu, uint64_t adapter, VkMemoryRequirements req, const void* next) {
    resource::Domain local{resource::Kind::Local, adapter};
    auto reservation = resource::applicationResources().reserve({{local, req.size}}, {"Shared encoder surface"});
    if (!reservation) {
        throw std::runtime_error("Shared texture device memory budget exceeded");
    }
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(gpu, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if (!(req.memoryTypeBits & (1u << i)) ||
            !(props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
            continue;
        }
        VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, next, req.size, i};
        check(vkAllocateMemory(device, &info, nullptr, &handle), "Allocate shared texture device memory");
        size = req.size;
        charge = reservation.value.commit(local, size);
        if (!charge) {
            throw std::runtime_error("Cannot account for shared texture");
        }
        return;
    }
    throw std::runtime_error("No device-local memory for shared texture");
}

SharedTexture::~SharedTexture() {
    if (sharedReady) {
        vkDestroySemaphore(device, sharedReady, nullptr);
    }
    if (image) {
        vkDestroyImage(device, image, nullptr);
    }
    if (output) {
        vkDestroyBuffer(device, output, nullptr);
    }
}

void SharedTexture::allocate(std::shared_ptr<VulkanContext> vk) {
    owner = std::move(vk);
    device = memoryAllocation.device = owner->device();
}

uint64_t VulkanExportDesc::adapterLuid() const {
    if (!vk || !vk->deviceLuidValid()) {
        throw std::invalid_argument("Texture sharing requires a Vulkan adapter LUID");
    }
    uint64_t adapter{};
    std::memcpy(&adapter, vk->deviceLuid().data(), sizeof(adapter));
    return adapter;
}

const ITextureTransferFactory* TextureTransferRegistry::find(TextureApi source, TextureApi target) {
    static const ITextureTransferFactory* const factories[] = {
        &cpuToVulkanFactory(), &vulkanToCpuFactory(), &d3d11ToVulkanFactory(), &vulkanToCudaFactory(),
        &vulkanToAmfFactory()
    };
    for (auto* factory : factories) {
        if (factory->sourceApi() == source && factory->targetApi() == target) {
            return factory;
        }
    }
    return nullptr;
}
} // namespace interop
} // namespace heisenberg::renderer
