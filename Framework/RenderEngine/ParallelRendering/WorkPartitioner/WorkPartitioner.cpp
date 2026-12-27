#include "WorkPartitioner.hpp"

#include <RenderEngine/ParallelRendering/ParallelCommandBuilder/CommandBuildContext.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace heisenberg::ParallelRendering {

PartitionPlan WorkPartitioner::plan(
    const MultithreadedRendering::RenderSnapshot& snapshot,
    std::span<const WorkItem> items,
    size_t workers,
    PartitionPolicy policy
) {
    if (!workers || !policy.targetCost || !policy.maxPartitions) {
        throw std::invalid_argument("Invalid CPU partition limits");
    }
    PartitionPlan plan;
    if (items.empty()) {
        return plan;
    }
    bool workerOnly = false;
    std::vector<uint64_t> costs;
    costs.reserve(items.size());
    for (const auto& item : items) {
        const auto& w = item.work;
        if (w.layer && *w.layer >= snapshot.layers.size()) {
            throw std::out_of_range("Unknown snapshot layer");
        }
        // Units are relative CPU costs. Image resolution alone does not predict recording cost.
        uint64_t cost = std::max(1u, w.cost);
        if (w.layer) {
            cost += snapshot.plan && !snapshot.sourceMode ? 3 : 1;
        }
        cost += w.operation.images.size() + w.operation.layout.size();
        if (cost > std::numeric_limits<uint64_t>::max() - plan.totalCost) {
            throw std::overflow_error("Frame cost overflow");
        }
        plan.totalCost += cost;
        costs.push_back(cost);
        workerOnly |= item.workerOnly;
    }
    size_t limit = std::min({workers, policy.maxPartitions, items.size()});
    plan.serial = !workerOnly && (plan.totalCost <= policy.serialThreshold || workers == 1);
    size_t count = plan.serial ? 1 : std::min<uint64_t>(limit, 1 + (plan.totalCost - 1) / policy.targetCost);
    uint64_t remaining = plan.totalCost;
    size_t begin = 0;
    for (size_t left = count; left; --left) {
        const auto target = 1 + (remaining - 1) / left;
        auto end = begin;
        uint64_t cost = 0;
        // Leave at least one item for each remaining partition.
        while (end < items.size() - (left - 1)) {
            if (cost && left > 1 && (cost >= target || costs[end] / 2 >= target - cost)) {
                break;
            }
            cost += costs[end++];
        }
        const auto index = plan.partitions.size();
        plan.partitions.push_back({index, begin, end, cost, index});
        begin = end;
        remaining -= cost;
    }
    return plan;
}

} // namespace heisenberg::ParallelRendering
