#pragma once
#include <volk.h>
#include "AllocationStats.hpp"
#include <memory>
#include <cstdint>

namespace heisenberg::RenderHardwareInterface {

// Private to native implementations. VMA declarations stay in the .cpp.
class MemoryAllocator {
public:
    MemoryAllocator(VkInstance, VkPhysicalDevice, VkDevice, bool deviceBudget);
    GpuResourceManagement::StatsReader statsReader() const;
    ~MemoryAllocator();
    MemoryAllocator(const MemoryAllocator&) = delete;
    MemoryAllocator& operator=(const MemoryAllocator&) = delete;

    struct Allocation;
    using Block = std::shared_ptr<Allocation>;
    Block buffer(const VkBufferCreateInfo&, VkBuffer&, bool host, bool read, uint64_t alignment, bool dedicated);
    Block image(const VkImageCreateInfo&, VkImage&, bool dedicated);
    void write(const Block&, const void*, uint64_t);
    void read(const Block&, void*, uint64_t);
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace heisenberg::RenderHardwareInterface
