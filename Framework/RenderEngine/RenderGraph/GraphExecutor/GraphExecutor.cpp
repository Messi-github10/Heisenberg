#include "GraphExecutor.hpp"
#include <algorithm>

namespace heisenberg::RenderGraph {

std::shared_ptr<GraphResources> GraphExecutor::bind(GraphRequest& request) {
    auto resources = std::make_shared<GraphResources>(request.builder, request.plan, std::move(request.inputs));
    try {
        if (!request.builder) throw std::invalid_argument("Missing graph builder");
        auto& graph = request.builder->graph();
        if (!request.plan) resources->plan_ = cache_.get(graph);
        else if (request.plan->key != GraphPlanCache::key(graph))
            throw std::invalid_argument("Compiled plan does not match graph");
        for (const auto& p : resources->plan().order) {
            auto& d = p.descriptor;
            auto& params = request.parameters[p.id];
            if (!request.builder->recorder(p.id))
                throw GraphError(p.id,invalid,d.name + ": missing recorder");
            if (params.bytes.size() != d.parameterBytes)
                throw GraphError(p.id,invalid,d.name + ": parameter size mismatch");
            if (!params.pipeline) {
                if (!d.layout.empty() || d.parameterBytes || !d.program.empty())
                    throw GraphError(p.id,invalid,d.name + ": missing pipeline");
                continue;
            }
            auto pin = api_.resources()->acquire(params.pipeline.id());
            const auto& layout = std::get<hw::ComputeLayout>(pin->description);
            if (d.type != PassType::Compute || layout.pushConstantBytes != d.parameterBytes ||
                layout.bindings.size() != d.layout.size())
                throw GraphError(p.id,invalid,d.name + ": pipeline layout mismatch");
            for (auto b : d.layout) {
                auto it = std::ranges::find(layout.bindings,b.slot,&hw::Binding::slot);
                if (it == layout.bindings.end() || it->type != b.type)
                    throw GraphError(p.id,invalid,d.name + ": pipeline binding mismatch");
            }
            resources->pipelines_.push_back(std::move(pin));
        }
        resources->bind(api_,pool_);
        return resources;
    } catch (...) {
        resources->giveBack(api_,pool_,{});
        throw;
    }
}

ParallelRendering::LayerWork GraphExecutor::work(std::shared_ptr<const GraphResources> resources,
                                                  size_t step, PassParameters params) {
    ParallelRendering::LayerWork work;
    work.cost = params.cost;
    work.record = [resources = std::move(resources),step,params = std::move(params)]
                  (const ParallelRendering::CommandBuildContext& c) {
        const auto& pass = resources->plan().order.at(step);
        resources->builder().recorder(pass.id)(PassContext(*resources,pass,params),c.builder);
    };
    return work;
}

void GraphExecutor::barriers(hw::DriverApi& api, const GraphResources& resources,
                             std::span<const Transition> transitions) {
    for (auto& t : transitions) api.barrier(resources.barrier(t));
}

std::vector<GraphOutput> GraphExecutor::finish(GraphResources& resources, const hw::Completion& point) {
    std::vector<GraphOutput> result;
    try {
        if (point.done.valid()) result = resources.outputs(point);
    } catch (...) {
        resources.giveBack(api_,pool_,point);
        throw;
    }
    resources.giveBack(api_,pool_,point);
    return result;
}

} // namespace heisenberg::RenderGraph
