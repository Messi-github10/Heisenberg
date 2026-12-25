#pragma once
#include <cstdint>
#include <vector>
#include <functional>

namespace heisenberg::GpuResourceManagement {

struct HeapStats {
    uint64_t capacity, budget, usage, blockBytes, allocationBytes;
    uint32_t blocks, allocations;
    bool deviceLocal;
    uint64_t largestFreeRange = 0;
};

struct AllocationStats {
    std::vector<HeapStats> heaps;
    bool deviceBudget = false; // Otherwise usage and budget are VMA estimates.
    bool detailed = false;
};
using StatsReader = std::function<AllocationStats(bool detailed)>;

} // namespace heisenberg::GpuResourceManagement
