#include <ResourceSystem/Monitor/AllocationStats.hpp>
#include <volk.h>
#include <vk_mem_alloc.h>

namespace heisenberg::resource::gpu {

AllocationStats sampleAllocator(VmaAllocator allocator, bool reported, bool detailed) {
    const VkPhysicalDeviceMemoryProperties* properties{};
    vmaGetMemoryProperties(allocator, &properties);
    VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(allocator, budgets);
    VmaTotalStatistics full{};
    if (detailed) vmaCalculateStatistics(allocator, &full);
    AllocationStats result{{}, reported, detailed};
    for (uint32_t i = 0; i < properties->memoryHeapCount; ++i) {
        auto& heap = properties->memoryHeaps[i];
        auto& b = budgets[i];
        auto& stats = detailed ? full.memoryHeap[i].statistics : b.statistics;
        result.heaps.push_back({heap.size, b.budget, b.usage, stats.blockBytes, stats.allocationBytes,
                                stats.blockCount, stats.allocationCount,
                                bool(heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT),
                                full.memoryHeap[i].unusedRangeSizeMax});
    }
    return result;
}

} // namespace heisenberg::resource::gpu
