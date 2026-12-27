#pragma once

#include <RenderEngine/ParallelRendering/RenderTaskGraph/RenderTaskContext.hpp>

namespace heisenberg::ParallelRendering {

struct ParallelCommandBuilder {
    // False means cancelled. Validation/recording errors propagate to JobSystem.
    // Only a fully built partition publishes any lists to its result slot.
    static bool build(RenderTaskContext&, const WorkPartition&);
};

} // namespace heisenberg::ParallelRendering
