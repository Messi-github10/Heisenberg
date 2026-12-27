#pragma once

#include <RenderEngine/ParallelRendering/RenderTaskGraph/RenderTaskContext.hpp>

namespace heisenberg::ParallelRendering {

struct ParallelPreparation {
    static void prepare(RenderTaskContext&, const WorkPartition&);
};

} // namespace heisenberg::ParallelRendering
