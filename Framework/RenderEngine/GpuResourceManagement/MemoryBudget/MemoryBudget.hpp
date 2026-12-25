#pragma once
#include "BudgetPolicy.hpp"
#include <ResourceSystem/Vulkan/MemoryAllocator/AllocationStats.hpp>
#include <span>

namespace heisenberg::GpuResourceManagement {

struct ExternalUsage { uint64_t identity; uint32_t heap; uint64_t bytes; };
struct Reclaimable { uint64_t idlePool = 0, resident = 0; };
struct HeapBudget {
    HeapStats stats;
    uint64_t externalBytes;
    Reclaimable reclaimable;
    BudgetAdvice advice;
};

// One instance per logical device. External and pool bytes are attribution,
// not extra usage on top of the driver-reported heap totals.
class MemoryBudget {
public:
    explicit MemoryBudget(BudgetPolicy policy = {}) : policy_(policy) {}
    std::vector<HeapBudget> update(const AllocationStats&, std::span<const Reclaimable> available,
                                   std::span<const ExternalUsage> external = {});
private:
    BudgetPolicy policy_;
    std::vector<Pressure> previous_;
};

} // namespace heisenberg::GpuResourceManagement
