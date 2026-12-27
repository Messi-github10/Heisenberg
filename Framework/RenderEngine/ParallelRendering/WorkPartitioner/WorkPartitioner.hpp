#pragma once

#include "PartitionPolicy.hpp"
#include "WorkPartition.hpp"

#include <RenderEngine/MultithreadedRendering/RenderSnapshot/RenderSnapshot.hpp>

#include <span>

namespace heisenberg::ParallelRendering {

struct WorkItem;

struct WorkPartitioner {
    static PartitionPlan plan(
        const MultithreadedRendering::RenderSnapshot&,
        std::span<const WorkItem>,
        size_t workers,
        PartitionPolicy = {}
    );
};

} // namespace heisenberg::ParallelRendering
