#include <Resources/ResourceSystem.hpp>

#include "GraphExecutor.hpp"

#include <algorithm>

#include <RenderEngine/RenderCommandSystem/CommandExecutor/CommandExecutor.hpp>

namespace heisenberg::RenderGraph {
GraphExecutor::GraphExecutor(hw::DriverApi& api)
    : api_(api), pool_(resource::applicationResources().borrowPool(api)) {}

std::shared_ptr<GraphResources> GraphExecutor::bind(GraphRequest& request) {
    return bindImpl(request, false);
}

std::shared_ptr<GraphResources> GraphExecutor::bindImpl(GraphRequest& request, bool singleBatch) {
    auto resources =
        std::make_shared<GraphResources>(request.builder, request.plan, std::move(request.inputs));
    try {
        if (!request.builder) {
            throw std::invalid_argument("Missing graph builder");
        }
        auto& graph = request.builder->graph();
        if (!request.plan) {
            resources->plan_ = cache_.get(graph);
        } else if (request.plan->key != GraphPlanCache::key(graph)) {
            throw std::invalid_argument("Compiled plan does not match graph");
        }
        for (const auto& p : resources->plan().order) {
            auto& d = p.descriptor;
            auto& params = request.parameters[p.id];
            if (!request.builder->recorder(p.id)) {
                throw GraphError(p.id, invalid, d.name + ": missing recorder");
            }
            if (params.bytes.size() != d.parameterBytes) {
                throw GraphError(p.id, invalid, d.name + ": parameter size mismatch");
            }
            if (!params.pipeline) {
                if (!d.layout.empty() || d.parameterBytes || !d.program.empty()) {
                    throw GraphError(p.id, invalid, d.name + ": missing pipeline");
                }
                continue;
            }
            auto pin = api_.resources()->acquire(params.pipeline.id());
            const auto& layout = std::get<hw::ComputeLayout>(pin->description);
            if (d.type != PassType::Compute || layout.pushConstantBytes != d.parameterBytes ||
                layout.bindings.size() != d.layout.size()) {
                throw GraphError(p.id, invalid, d.name + ": pipeline layout mismatch");
            }
            for (auto b : d.layout) {
                auto it = std::ranges::find(layout.bindings, b.slot, &hw::Binding::slot);
                if (it == layout.bindings.end() || it->type != b.type) {
                    throw GraphError(p.id, invalid, d.name + ": pipeline binding mismatch");
                }
            }
            resources->pipelines_.push_back(std::move(pin));
        }
        resources->bind(api_, pool_.get(), singleBatch);
        return resources;
    } catch (...) {
        resources->giveBack(api_, pool_.get(), {});
        throw;
    }
}

hw::Completion GraphExecutor::executeExternal(
    GraphRequest& request,
    std::map<GraphResourceHandle, hw::ExternalImage> images
) {
    std::shared_ptr<GraphResources> resources;
    std::vector<hw::Texture> borrowed;
    hw::Completion point;
    try {
        if (!request.builder) {
            throw std::invalid_argument("Missing graph builder");
        }
        const auto& graph = request.builder->graph();
        for (auto& [h, image] : images) {
            const auto& d = graph.desc(graph.index(h));
            auto texture = api_.importImage(std::move(image));
            borrowed.push_back(texture);
            if (!request.inputs
                     .emplace(
                         h,
                         ExternalBinding{
                             texture,
                             d.contract,
                             {d.initialized ? hw::Access::ComputeRead : hw::Access::ComputeWrite}
                         }
                     )
                     .second) {
                throw std::invalid_argument("Duplicate external binding");
            }
        }
        resources = bindImpl(request, true);
        size_t step = 0;
        for (const auto& pass : resources->plan().order) {
            const auto& params = request.parameters.at(pass.id);
            rc::CommandList list;
            rc::CommandBuilder builder(list, api_.resources(), api_.capabilities());
            request.builder->recorder(pass.id)(PassContext(*resources, pass, params), builder);
            list.seal();
            const auto& sync = resources->barriers().at(step++);
            barriers(api_, *resources, sync.before);
            rc::CommandExecutor::execute({api_, pass.id}, list);
            barriers(api_, *resources, sync.after);
        }
        if (!step && !resources->barriers().empty()) {
            barriers(api_, *resources, resources->barriers().front().after);
        }
        for (const auto& read : request.readbacks) {
            api_.readback(read);
        }
        for (auto& [_, view] : resources->views_) {
            api_.destroy(view);
        }
        resources->views_.clear();
        // Command lists are consumed. Release the CPU pins before retiring the
        // imported handles. Device resources remain alive through completion.
        for (auto& slot : resources->slots_) {
            if (!slot.loan) {
                slot.hold.reset();
            }
        }
        for (auto texture : borrowed) {
            api_.destroy(texture);
        }
        point = api_.submit();
    } catch (...) {
        api_.cancel();
        if (resources) {
            resources->giveBack(api_, pool_.get(), {});
        }
        throw;
    }
    resources->setup_ = point;
    resources->giveBack(api_, pool_.get(), point);
    return point;
}

ParallelRendering::LayerWork
GraphExecutor::work(std::shared_ptr<const GraphResources> resources, size_t step, PassParameters params) {
    ParallelRendering::LayerWork work;
    work.cost = params.cost;
    work.record = [resources = std::move(resources), step,
                   params = std::move(params)](const ParallelRendering::CommandBuildContext& c) {
        const auto& pass = resources->plan().order.at(step);
        resources->builder().recorder(pass.id)(PassContext(*resources, pass, params), c.builder);
    };
    return work;
}

void GraphExecutor::barriers(
    hw::DriverApi& api,
    const GraphResources& resources,
    std::span<const Transition> transitions
) {
    for (auto& t : transitions) {
        api.barrier(resources.barrier(t));
    }
}

std::vector<GraphOutput> GraphExecutor::finish(GraphResources& resources, const hw::Completion& point) {
    std::vector<GraphOutput> result;
    try {
        if (point.done.valid()) {
            result = resources.outputs(point);
        }
    } catch (...) {
        resources.giveBack(api_, pool_.get(), point);
        throw;
    }
    resources.giveBack(api_, pool_.get(), point);
    return result;
}

} // namespace heisenberg::RenderGraph
