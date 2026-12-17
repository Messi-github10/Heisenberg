#pragma once
#include <cstdint>

namespace heisenberg::GpuResourceManagement {

enum class Pressure { Normal, Elevated, Critical };
enum class Workload { Preview, Export };
struct BudgetAdvice {
    Pressure pressure = Pressure::Normal;
    uint64_t trimPool = 0, evictCache = 0;
    bool reduceFrames = false;
    bool allowPrefetch = true;
};
struct BudgetPolicy {
    double recover = 0.70, elevated = 0.80, critical = 0.95;
    int previewPriority = 100, exportPriority = 50;
    BudgetAdvice evaluate(Pressure previous, uint64_t usage, uint64_t budget,
                          uint64_t idle, uint64_t evictable) const;
};

} // namespace heisenberg::GpuResourceManagement
