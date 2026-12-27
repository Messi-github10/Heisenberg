#pragma once

#include <cstdint>
#include <cstddef>
#include <vector>

namespace heisenberg::ParallelRendering {

struct WorkPartition {
    size_t index;
    size_t begin, end; // Half-open range of items in planned pass/layer order.
    uint64_t cost;
    size_t resultSlot;
};

struct PartitionPlan {
    bool serial = true;
    uint64_t totalCost = 0;
    std::vector<WorkPartition> partitions;
};

} // namespace heisenberg::ParallelRendering
