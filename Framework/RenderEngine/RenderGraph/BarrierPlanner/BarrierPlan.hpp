#pragma once

#include <RenderEngine/RenderGraph/GraphResources/ResourceAccess.hpp>

#include <optional>

namespace heisenberg::RenderGraph {

enum class Hazard { RAW, WAR, WAW, Transition, Alias };

struct Transition {
    uint32_t slot;
    Range range;
    hw::Access before, after;
    Hazard hazard;
};

struct Boundary {
    uint32_t step, slot;
    Range range;
    hw::Access state;
};

struct BarrierStep {
    std::vector<Transition> before, after;
};

struct BarrierPlan {
    std::vector<BarrierStep> steps;
    std::vector<Boundary> first, last;
    std::vector<std::pair<uint32_t, Range>> untouched;
};

struct BoundaryState {
    std::optional<hw::Access> initial, final;
    hw::Completion ready;
};

} // namespace heisenberg::RenderGraph
