#pragma once

#include <cstddef>
#include <cstdint>

namespace heisenberg::ParallelRendering {

struct PartitionPolicy {
    uint64_t serialThreshold = 4;
    uint64_t targetCost = 4;
    size_t maxPartitions = 16;
};

} // namespace heisenberg::ParallelRendering
