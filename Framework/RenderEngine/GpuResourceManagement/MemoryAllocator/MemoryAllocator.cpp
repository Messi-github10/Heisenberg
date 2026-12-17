#include "MemoryAllocator.hpp"
#include <vk_mem_alloc.h>
#include <stdexcept>
#include <cstring>
#include <mutex>
#include <map>
#include <atomic>

namespace heisenberg::GpuResourceManagement {
AllocationStats sampleAllocator(VmaAllocator, bool reported, bool detailed);
}

namespace heisenberg::RenderHardwareInterface {

struct MemoryAllocator::Impl {
    VmaAllocator allocator{};
    bool reported = false;
    std::atomic<uint32_t> sampleIndex{0};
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

MemoryAllocator::MemoryAllocator(VkInstance instance, VkPhysicalDevice gpu, VkDevice device, bool deviceBudget) {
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
    impl_->reported = deviceBudget;
    if (deviceBudget) info.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
    info.instance = instance;
    info.physicalDevice = gpu;
    info.device = device;
    info.vulkanApiVersion = VK_API_VERSION_1_2;
    info.pVulkanFunctions = &funcs;
    if (vmaCreateAllocator(&info, &impl_->allocator) != VK_SUCCESS)
        throw std::runtime_error("VMA initialization failed");
    existing = impl_;
}

GpuResourceManagement::StatsReader MemoryAllocator::statsReader() const {
    return [weak = std::weak_ptr(impl_)](bool detailed) {
        auto owner = weak.lock();
        if (!owner) throw std::logic_error("GPU allocator has shut down");
        if (owner->reported) vmaSetCurrentFrameIndex(owner->allocator, ++owner->sampleIndex);
        return GpuResourceManagement::sampleAllocator(owner->allocator, owner->reported, detailed);
    };
}

MemoryAllocator::~MemoryAllocator() = default;

MemoryAllocator::Block MemoryAllocator::buffer(const VkBufferCreateInfo& info, VkBuffer& buffer,
                                               bool host, bool read, uint64_t alignment, bool dedicated) {
    auto block = std::make_shared<Allocation>();
    block->owner = impl_;
    block->allocator = impl_->allocator;
    VmaAllocationCreateInfo request{};
    request.usage = host ? VMA_MEMORY_USAGE_AUTO_PREFER_HOST : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (host) request.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
        (read ? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT : VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    if (dedicated) request.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    VmaAllocationInfo details{};
    if (vmaCreateBufferWithAlignment(block->allocator, &info, &request, alignment, &block->buffer, &block->memory, &details) != VK_SUCCESS)
        throw std::runtime_error("VMA buffer allocation failed");
    buffer = block->buffer;
    block->mapped = details.pMappedData;
    return block;
}

MemoryAllocator::Block MemoryAllocator::image(const VkImageCreateInfo& info, VkImage& image, bool dedicated) {
    auto block = std::make_shared<Allocation>();
    block->owner = impl_;
    block->allocator = impl_->allocator;
    VmaAllocationCreateInfo request{};
    request.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (dedicated) request.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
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
