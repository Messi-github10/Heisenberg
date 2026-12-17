#pragma once
#include "AliasingPlan.hpp"
#include <span>

namespace heisenberg::GpuResourceManagement {

class TransientAllocator {
public:
    static AliasingPlan plan(std::span<const TransientResource>, std::span<const PassDependency>);
};

} // namespace heisenberg::GpuResourceManagement
