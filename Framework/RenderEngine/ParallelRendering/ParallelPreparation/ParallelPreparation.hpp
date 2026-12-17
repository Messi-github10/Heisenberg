#pragma once
#include "../RenderTaskGraph/RenderTaskContext.hpp"

namespace heisenberg::ParallelRendering {

struct ParallelPreparation {
    static void prepare(RenderTaskContext&, const WorkPartition&);
};

} // namespace heisenberg::ParallelRendering
