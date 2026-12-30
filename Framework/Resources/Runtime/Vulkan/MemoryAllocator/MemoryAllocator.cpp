#include <Resources/ResourceBusy.hpp>
#include "MemoryAllocator.hpp"

#include <vk_mem_alloc.h>

#include <stdexcept>
#include <cstring>
#include <mutex>
#include <map>
#include <atomic>

namespace heisenberg::resource::gpu {
AllocationStats sampleAllocator(VmaAllocator, bool reported, bool detailed);
}

namespace heisenberg::RenderHardwareInterface {

struct MemoryAllocator::Impl {
    std::shared_ptr<void> lifetime;
    std::mutex sampling;
    VmaAllocator allocator{};
    std::atomic<bool> active{true};
    bool reported = false;
    std::atomic<uint32_t> sampleIndex{0};
    resource::ResourceBudget budget;
    resource::DeviceId adapter{};
    VkPhysicalDeviceMemoryProperties properties{};
    PFN_vkAllocateMemory allocate{};
    PFN_vkFreeMemory release{};
    std::mutex mutex;
    std::map<VkDeviceMemory, resource::Allocation> blocks;

    // VMA invokes the device functions synchronously on the caller thread.
    // Scope the owning generation even for nested calls and final release.
    inline static thread_local Impl* current = nullptr;

    struct Scope {
        Impl* previous;

        explicit Scope(Impl* impl) : previous(current) {
            current = impl;
        }

        ~Scope() {
            current = previous;
        }
    };

    static VKAPI_ATTR VkResult VKAPI_CALL allocateMemory(
        VkDevice device,
        const VkMemoryAllocateInfo* info,
        const VkAllocationCallbacks* callbacks,
        VkDeviceMemory* out
    ) noexcept {
        auto& self = *current;
        auto heap = self.properties.memoryTypes[info->memoryTypeIndex].heapIndex;
        bool local = self.properties.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
        resource::Domain domain{local ? resource::Kind::Local : resource::Kind::NonLocal, self.adapter};
        VkDeviceMemory memory{};
        try {
            auto room = self.budget.reserve({{domain, info->allocationSize}}, {"VMA"});
            if (!room) {
                return VK_ERROR_OUT_OF_DEVICE_MEMORY;
            }
            auto status = self.allocate(device, info, callbacks, &memory);
            if (status != VK_SUCCESS) {
                return status;
            }
            auto charge = room.value.commit(domain, info->allocationSize);
            std::lock_guard lock(self.mutex);
            self.blocks.emplace(memory, std::move(charge));
            *out = memory;
            return VK_SUCCESS;
        } catch (...) {
            if (memory) {
                self.release(device, memory, callbacks);
            }
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }
    }

    static VKAPI_ATTR void VKAPI_CALL
    freeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* callbacks) noexcept {
        auto& self = *current;
        decltype(blocks)::node_type charge;
        {
            std::lock_guard lock(self.mutex);
            charge = self.blocks.extract(memory);
        }
        self.release(device, memory, callbacks);
    }

    ~Impl() {
        Scope scope(this);
        if (allocator) {
            vmaDestroyAllocator(allocator);
        }
    }
};

struct MemoryAllocator::Allocation {
    std::shared_ptr<Impl> owner;
    VmaAllocator allocator{};
    VmaAllocation memory{};
    VkBuffer buffer{};
    VkImage image{};
    void* mapped{};
    uint64_t size{};

    ~Allocation() {
        Impl::Scope scope(owner.get());
        if (buffer) {
            vmaDestroyBuffer(allocator, buffer, memory);
        }
        if (image) {
            vmaDestroyImage(allocator, image, memory);
        }
    }
};

MemoryAllocator::MemoryAllocator(
    VkInstance instance,
    VkPhysicalDevice gpu,
    VkDevice device,
    bool deviceBudget,
    std::shared_ptr<void> lifetime,
    resource::ResourceBudget budget,
    resource::DeviceId adapter,
    const VolkDeviceTable& dispatch
) {
    impl_ = std::make_shared<Impl>();
    impl_->lifetime = std::move(lifetime);
    Impl::Scope scope(impl_.get());
    impl_->budget = std::move(budget);
    impl_->adapter = adapter;
    vkGetPhysicalDeviceMemoryProperties(gpu, &impl_->properties);
    impl_->allocate = dispatch.vkAllocateMemory;
    impl_->release = dispatch.vkFreeMemory;
    VmaVulkanFunctions funcs{};
    funcs.vkAllocateMemory = Impl::allocateMemory;
    funcs.vkFreeMemory = Impl::freeMemory;
    funcs.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    funcs.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
    VmaAllocatorCreateInfo info{};
    impl_->reported = deviceBudget;
    if (deviceBudget) {
        info.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
    }
    info.instance = instance;
    info.physicalDevice = gpu;
    info.device = device;
    info.vulkanApiVersion = VK_API_VERSION_1_2;
    info.pVulkanFunctions = &funcs;
    if (vmaCreateAllocator(&info, &impl_->allocator) != VK_SUCCESS) {
        throw std::runtime_error("VMA initialization failed");
    }
}

resource::gpu::StatsReader MemoryAllocator::statsReader() const {
    return [weak = std::weak_ptr(impl_)](bool detailed) {
        auto owner = weak.lock();
        if (!owner || !owner->active) {
            throw std::logic_error("GPU allocator has shut down");
        }
        std::lock_guard lock(owner->sampling);
        if (owner->reported) {
            vmaSetCurrentFrameIndex(owner->allocator, ++owner->sampleIndex);
        }
        return resource::gpu::sampleAllocator(owner->allocator, owner->reported, detailed);
    };
}

void MemoryAllocator::retire() noexcept {
    impl_->active = false;
}

MemoryAllocator::~MemoryAllocator() {
    retire();
}

MemoryAllocator::Block MemoryAllocator::buffer(
    const VkBufferCreateInfo& info,
    VkBuffer& buffer,
    bool host,
    bool read,
    uint64_t alignment,
    bool dedicated
) {
    if (!impl_->active) {
        throw std::runtime_error("Vulkan allocator retired");
    }
    Impl::Scope scope(impl_.get());
    auto block = std::make_shared<Allocation>();
    block->owner = impl_;
    block->allocator = impl_->allocator;
    VmaAllocationCreateInfo request{};
    request.usage = host ? VMA_MEMORY_USAGE_AUTO_PREFER_HOST : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (host) {
        request.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
                        (read ? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT
                              : VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    }
    if (dedicated) {
        request.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    }
    VmaAllocationInfo details{};
    if (vmaCreateBufferWithAlignment(
            block->allocator, &info, &request, alignment, &block->buffer, &block->memory, &details
        ) != VK_SUCCESS) {
        throw std::runtime_error("VMA buffer allocation failed");
    }
    buffer = block->buffer;
    block->size = info.size;
    block->mapped = details.pMappedData;
    return block;
}

MemoryAllocator::Block MemoryAllocator::image(const VkImageCreateInfo& info, VkImage& image, bool dedicated) {
    if (!impl_->active) {
        throw std::runtime_error("Vulkan allocator retired");
    }
    Impl::Scope scope(impl_.get());
    auto block = std::make_shared<Allocation>();
    block->owner = impl_;
    block->allocator = impl_->allocator;
    VmaAllocationCreateInfo request{};
    request.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (dedicated) {
        request.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    }
    const auto result =
        vmaCreateImage(block->allocator, &info, &request, &block->image, &block->memory, nullptr);
    if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY) {
        throw resource::ResourceBusy("VMA image allocation failed");
    }
    if (result != VK_SUCCESS) {
        throw std::runtime_error("VMA image allocation failed");
    }
    image = block->image;
    return block;
}

void MemoryAllocator::write(const Block& b, const void* src, uint64_t size) {
    if (!impl_->active || !src || !b || b->owner != impl_ || !b->mapped || size > b->size) {
        throw std::invalid_argument("Invalid buffer write");
    }
    std::memcpy(b->mapped, src, size);
    if (vmaFlushAllocation(b->allocator, b->memory, 0, size) != VK_SUCCESS) {
        throw std::runtime_error("VMA flush failed");
    }
}

void MemoryAllocator::read(const Block& b, void* dst, uint64_t size) {
    if (!dst) {
        throw std::invalid_argument("Null destination");
    }
    std::memcpy(dst, mappedRead(b, size), size);
}

const void* MemoryAllocator::mappedRead(const Block& b, uint64_t size) {
    if (!impl_->active || !b || b->owner != impl_ || !b->mapped || size > b->size) {
        throw std::invalid_argument("Invalid buffer read");
    }
    if (vmaInvalidateAllocation(b->allocator, b->memory, 0, size) != VK_SUCCESS) {
        throw std::runtime_error("VMA invalidate failed");
    }
    return b->mapped;
}

} // namespace heisenberg::RenderHardwareInterface
