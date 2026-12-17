#pragma once
#include "PassContext.hpp"
#include "../GraphCompiler/GraphPlanCache.hpp"
#include <RenderEngine/ParallelRendering/ParallelCommandBuilder/CommandBuildContext.hpp>

namespace heisenberg::RenderGraph {

struct GraphRequest {
    std::shared_ptr<const GraphBuilder> builder;
    GraphPlan plan; // Optional precompiled plan. Otherwise use the render thread's cache.
    ExternalBindings inputs;
    std::map<PassId,PassParameters> parameters;
};

// Render thread owns the pool and cache. Only the returned work runs on workers.
class GraphExecutor {
public:
    explicit GraphExecutor(hw::DriverApi& api) : api_(api), pool_(api) {}
    std::shared_ptr<GraphResources> bind(GraphRequest&);
    static ParallelRendering::LayerWork work(std::shared_ptr<const GraphResources>, size_t step, PassParameters);
    static void barriers(hw::DriverApi&, const GraphResources&, std::span<const Transition>);
    std::vector<GraphOutput> finish(GraphResources&, const hw::Completion&);
private:
    hw::DriverApi& api_;
    gpu::ResourcePool pool_;
    GraphPlanCache cache_;
};

} // namespace heisenberg::RenderGraph
