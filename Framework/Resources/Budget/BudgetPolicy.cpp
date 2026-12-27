#include "BudgetPolicy.hpp"

#include <stdexcept>
#include <algorithm>

namespace heisenberg::resource::gpu {

BudgetAdvice BudgetPolicy::evaluate(
    Pressure previous,
    uint64_t usage,
    uint64_t budget,
    uint64_t idle,
    uint64_t evictable
) const {
    if (!(0 < recover && recover < elevated && elevated < critical && critical <= 1)) {
        throw std::invalid_argument("Invalid GPU budget thresholds");
    }
    double load = budget ? double(usage) / double(budget) : 1.0;
    BudgetAdvice advice;
    if (load >= critical) {
        advice.pressure = Pressure::Critical;
    } else if (load >= elevated || (previous != Pressure::Normal && load > recover)) {
        advice.pressure = Pressure::Elevated;
    }
    if (advice.pressure == Pressure::Normal) {
        return advice;
    }
    advice.allowPrefetch = false;
    uint64_t target = static_cast<uint64_t>(recover * double(budget));
    uint64_t excess = usage > target ? usage - target : 0;
    advice.trimPool = std::min(idle, excess);
    advice.evictCache = std::min(evictable, excess - advice.trimPool);
    advice.reduceFrames = advice.pressure == Pressure::Critical &&
                          (budget == 0 || excess > advice.trimPool + advice.evictCache);
    return advice;
}

} // namespace heisenberg::resource::gpu
