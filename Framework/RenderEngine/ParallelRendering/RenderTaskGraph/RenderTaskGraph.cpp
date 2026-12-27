#include "RenderTaskGraph.hpp"

#include <RenderEngine/ParallelRendering/ParallelPreparation/ParallelPreparation.hpp>
#include <RenderEngine/ParallelRendering/ParallelCommandBuilder/ParallelCommandBuilder.hpp>
#include <Execution/JobSystem/JobSystem.hpp>

namespace heisenberg::ParallelRendering {

void RenderTaskContext::partition(size_t workers, PartitionPolicy policy) {
    if (!snapshot || !resources) {
        throw std::invalid_argument("Missing render task inputs");
    }
    plan = WorkPartitioner::plan(*snapshot, items, workers, policy);
    prepared.resize(items.size());
    bindings.resize(items.size());
    results.resize(plan.partitions.size());
    for (size_t i = 0; i < items.size(); ++i) {
        bindings[i] = std::move(items[i].work.bindings);
    }
}

void RenderTaskGraph::runInline(RenderTaskContext& ctx, Stage stage) {
    for (const auto& part : ctx.plan.partitions) {
        if (ctx.stop.stop_requested()) {
            return;
        }
        if (stage != Stage::Build) {
            ParallelPreparation::prepare(ctx, part);
        }
        if (stage != Stage::Prepare && !ParallelCommandBuilder::build(ctx, part)) {
            return;
        }
    }
}

JobHandle RenderTaskGraph::submit(
    JobSystem& jobs,
    std::shared_ptr<RenderTaskContext> ctx,
    Stage stage,
    JobCategory category,
    Post post,
    Completion done
) {
    if (!ctx) {
        throw std::invalid_argument("Missing render task context");
    }
    JobSubmission work;
    work.category = category;
    work.input = ctx->snapshot;
    work.output = ctx;
    work.post = std::move(post);
    work.onComplete = std::move(done);
    ctx->stop = work.stopToken();
    auto join = work.graph.emplace([] {}).name("Frame results");
    for (auto part : ctx->plan.partitions) {
        tf::Task prepare;
        if (stage != Stage::Build) {
            prepare = work.graph.emplace(
                                    [ctx, part] { ParallelPreparation::prepare(*ctx, part); }
            ).name("Prepare " + std::to_string(part.index));
        }
        if (stage == Stage::Prepare) {
            prepare.precede(join);
        } else {
            auto build = work.graph.emplace(
                                       [ctx, part] { ParallelCommandBuilder::build(*ctx, part); }
            ).name("Build " + std::to_string(part.index));
            if (stage == Stage::PrepareAndBuild) {
                prepare.precede(build);
            }
            build.precede(join);
        }
    }
    return jobs.submit(std::move(work));
}

} // namespace heisenberg::ParallelRendering
