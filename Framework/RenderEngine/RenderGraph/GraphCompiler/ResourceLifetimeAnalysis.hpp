#pragma once

#include <RenderEngine/RenderGraph/DependencyGraph/DependencyGraph.hpp>
#include <RenderEngine/RenderGraph/TransientAllocator/TransientAllocator.hpp>

namespace heisenberg::RenderGraph {

struct Lifetime {
    uint32_t first = invalid, last = 0;
    NodeId root = invalid;
    uint32_t slot = invalid;
    bool output = false;

    bool live() const {
        return first != invalid;
    }

    void touch(uint32_t pass) {
        first = std::min(first, pass);
        last = std::max(last, pass);
    }
};

struct PhysicalSlot {
    ResourceSpec spec;
    uint32_t external = invalid;
};

struct AllocationPlan {
    std::vector<Lifetime> lifetimes;
    AliasingPlan aliases;
    std::vector<PhysicalSlot> slots;
    uint64_t transientBytes = 0, unaliasedBytes = 0;
};

struct ResourceLifetimeAnalysis {
    static AllocationPlan analyze(const DependencyGraph&, std::span<const PassNode>);
};

} // namespace heisenberg::RenderGraph
