#include "MemoryAllocator.hpp"
#include <vk_mem_alloc.h>
#include <stdexcept>
#include <cstring>
#include <mutex>
#include <map>

namespace heisenberg::RenderHardwareInterface {

struct MemoryAllocator::Impl {
    VmaAllocator allocator{};
    ~Impl() { if (allocator) vmaDestroyAllocator(allocator); }
};
struct MemoryAllocator::Allocation {
    std::shared_ptr<Impl> owner;
    VmaAllocator allocator{};
    VmaAllocation memory{};
    VkBuffer buffer{};
    VkImage image{};
    void* mapped{};
    ~Allocation() {
        if (buffer) vmaDestroyBuffer(allocator, buffer, memory);
        if (image) vmaDestroyImage(allocator, image, memory);
    }
};

MemoryAllocator::MemoryAllocator(VkInstance instance, VkPhysicalDevice gpu, VkDevice device) {
    // Preview and export can share a logical device. VMA synchronizes its pools internally.
    static std::mutex mutex;
    static std::map<VkDevice, std::weak_ptr<Impl>> devices;
    std::lock_guard lock(mutex);
    std::erase_if(devices, [](auto& entry) { return entry.second.expired(); });
    auto& existing = devices[device];
    impl_ = existing.lock();
    if (impl_) return;
    impl_ = std::make_shared<Impl>();
    VmaVulkanFunctions funcs{};
    funcs.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    funcs.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
    VmaAllocatorCreateInfo info{};
    info.instance = instance;
    info.physicalDevice = gpu;
    info.device = device;
    info.vulkanApiVersion = VK_API_VERSION_1_2;
    info.pVulkanFunctions = &funcs;
    if (vmaCreateAllocator(&info, &impl_->allocator) != VK_SUCCESS)
        throw std::runtime_error("VMA initialization failed");
    existing = impl_;
}

MemoryAllocator::~MemoryAllocator() = default;

MemoryAllocator::Block MemoryAllocator::buffer(const VkBufferCreateInfo& info, VkBuffer& buffer,
                                               bool host, bool read) {
    auto block = std::make_shared<Allocation>();
    block->owner = impl_;
    block->allocator = impl_->allocator;
    VmaAllocationCreateInfo request{};
    request.usage = host ? VMA_MEMORY_USAGE_AUTO_PREFER_HOST : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (host) request.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
        (read ? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT : VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    VmaAllocationInfo details{};
    if (vmaCreateBuffer(block->allocator, &info, &request, &block->buffer, &block->memory, &details) != VK_SUCCESS)
        throw std::runtime_error("VMA buffer allocation failed");
    buffer = block->buffer;
    block->mapped = details.pMappedData;
    return block;
}

MemoryAllocator::Block MemoryAllocator::image(const VkImageCreateInfo& info, VkImage& image) {
    auto block = std::make_shared<Allocation>();
    block->owner = impl_;
    block->allocator = impl_->allocator;
    VmaAllocationCreateInfo request{};
    request.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (vmaCreateImage(block->allocator, &info, &request, &block->image, &block->memory, nullptr) != VK_SUCCESS)
        throw std::runtime_error("VMA image allocation failed");
    image = block->image;
    return block;
}

void MemoryAllocator::write(const Block& b, const void* src, uint64_t size) {
    std::memcpy(b->mapped, src, size);
    if (vmaFlushAllocation(b->allocator, b->memory, 0, size) != VK_SUCCESS)
        throw std::runtime_error("VMA flush failed");
}

void MemoryAllocator::read(const Block& b, void* dst, uint64_t size) {
    if (vmaInvalidateAllocation(b->allocator, b->memory, 0, size) != VK_SUCCESS)
        throw std::runtime_error("VMA invalidate failed");
    std::memcpy(dst, b->mapped, size);
}

} // namespace heisenberg::RenderHardwareInterface
