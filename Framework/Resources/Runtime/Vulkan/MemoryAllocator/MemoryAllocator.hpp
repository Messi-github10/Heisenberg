#pragma once

#include <volk.h>

#include <Resources/Budget/ResourceBudget.hpp>
#include <Resources/Monitor/AllocationStats.hpp>

#include <memory>
#include <cstdint>

namespace heisenberg::renderer {
class VulkanContext;
}

namespace heisenberg::RenderHardwareInterface {

// Private to native implementations. VMA declarations stay in the .cpp.
class MemoryAllocator {
    friend class renderer::VulkanContext;
    MemoryAllocator(
        VkInstance,
        VkPhysicalDevice,
        VkDevice,
        bool,
        std::shared_ptr<void>,
        resource::ResourceBudget,
        resource::DeviceId,
        const VolkDeviceTable&
    );

  public:
    resource::gpu::StatsReader statsReader() const;
    ~MemoryAllocator();
    void retire() noexcept;
    MemoryAllocator(const MemoryAllocator&) = delete;
    MemoryAllocator& operator=(const MemoryAllocator&) = delete;

    struct Allocation;
    using Block = std::shared_ptr<Allocation>;
    Block
    buffer(const VkBufferCreateInfo&, VkBuffer&, bool host, bool read, uint64_t alignment, bool dedicated);
    Block image(const VkImageCreateInfo&, VkImage&, bool dedicated);
    void write(const Block&, const void*, uint64_t);
    void read(const Block&, void*, uint64_t);
    const void* mappedRead(const Block&, uint64_t);

  private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace heisenberg::RenderHardwareInterface
