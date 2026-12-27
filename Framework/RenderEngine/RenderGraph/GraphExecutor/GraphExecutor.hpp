#pragma once

#include "PassContext.hpp"

#include <RenderEngine/RenderGraph/GraphCompiler/GraphPlanCache.hpp>
#include <RenderEngine/ParallelRendering/ParallelCommandBuilder/CommandBuildContext.hpp>

namespace heisenberg::RenderGraph {

struct GraphRequest {
    std::shared_ptr<const GraphBuilder> builder;
    GraphPlan plan; // Optional precompiled plan. Otherwise use the render thread's cache.
    ExternalBindings inputs;
    std::map<PassId, PassParameters> parameters;
    // Imported storage buffers copied out after the last compute pass.
    std::vector<hw::Readback> readbacks;
};

// Render thread borrows the driver pool and owns the plan cache. Only the returned work runs on workers.
class GraphExecutor {
  public:
    explicit GraphExecutor(hw::DriverApi& api);
    std::shared_ptr<GraphResources> bind(GraphRequest&);
    // Execute a graph whose imported images must be returned in the same
    // recording. Only the external provider owns the resulting pixels.
    hw::Completion executeExternal(GraphRequest&, std::map<GraphResourceHandle, hw::ExternalImage>);
    static ParallelRendering::LayerWork
    work(std::shared_ptr<const GraphResources>, size_t step, PassParameters);
    static void barriers(hw::DriverApi&, const GraphResources&, std::span<const Transition>);
    std::vector<GraphOutput> finish(GraphResources&, const hw::Completion&);

  private:
    std::shared_ptr<GraphResources> bindImpl(GraphRequest&, bool singleBatch);
    hw::DriverApi& api_;
    gpu::ResourcePoolLease pool_;
    GraphPlanCache cache_;
};

} // namespace heisenberg::RenderGraph
