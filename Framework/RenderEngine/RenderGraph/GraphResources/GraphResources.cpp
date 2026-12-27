#include "GraphResources.hpp"

#include <RenderEngine/RenderGraph/BarrierPlanner/BarrierPlanner.hpp>
#include <RenderEngine/RenderGraph/GraphCompiler/GraphCompiler.hpp>

#include <set>

namespace heisenberg::RenderGraph {

namespace {
hw::ResourceId idOf(const PhysicalResource& resource) {
    return std::visit([](auto h) { return h.id(); }, resource);
}

void validateInput(
    const GraphResourceDesc& d,
    const ExternalBinding& input,
    const hw::ResourceInfo& info,
    const hw::DriverApi& api
) {
    bool compatible = false;
    if (auto* b = std::get_if<hw::BufferDescriptor>(&d.spec)) {
        auto* actual = std::get_if<hw::BufferDescriptor>(&info.description);
        compatible = actual && gpu::BufferPool::compatible(*actual, *b);
    } else {
        auto* actual = std::get_if<hw::TextureDescriptor>(&info.description);
        compatible = actual && gpu::TexturePool::compatible(*actual, std::get<hw::TextureDescriptor>(d.spec));
    }
    if (!compatible || d.contract != input.contract || (d.initialized && !input.state.initial)) {
        throw std::invalid_argument("Incompatible graph input or missing initial state: " + d.name);
    }
    auto& ready = input.state.ready;
    if (ready.done.valid()) {
        // An earlier publication on this driver's single queue is an implicit wait.
        // Never block the recording thread on an unrelated or future submission.
        if (ready.ready()) {
            ready.wait();
        } else if (ready.owner != info.id.owner || !ready.recording || ready.recording >= api.recording()) {
            throw std::invalid_argument("Unordered graph input: " + d.name);
        }
    } else if (ready.value || ready.owner || ready.recording) {
        throw std::invalid_argument("Missing graph completion signal");
    }
}
} // namespace

const PhysicalResource& GraphResources::physical(GraphResourceHandle h) const {
    auto node = builder_->graph().index(h);
    return slots_.at(plan_->allocation.lifetimes.at(node).slot).resource;
}

hw::Barrier GraphResources::barrier(const Transition& t) const {
    return {idOf(slots_.at(t.slot).resource), t.before, t.after, t.range.offset, t.range.count,
            t.hazard == Hazard::Alias};
}

void GraphResources::bind(hw::DriverApi& api, gpu::ResourcePool& pool, bool singleBatch) {
    if (!singleBatch && !api.idle()) {
        throw std::logic_error("Graph setup requires an empty recording");
    }
    const auto& graph = builder_->graph();
    const auto& allocation = plan_->allocation;
    slots_.resize(allocation.slots.size());
    std::set<hw::ResourceId> bound;
    for (auto& [h, input] : inputs_) {
        if (desc(h).source == Source::Transient || h.version) {
            throw std::invalid_argument("External binding must target an imported base version");
        }
    }
    for (size_t i = 0; i < slots_.size(); ++i) {
        auto external = allocation.slots[i].external;
        if (external == invalid) {
            continue;
        }
        const auto& d = graph.resources()[external];
        auto it = inputs_.find(graph.base(external));
        if (it == inputs_.end()) {
            throw std::invalid_argument("Missing graph input: " + d.name);
        }
        auto& slot = slots_[i];
        slot.resource = it->second.resource;
        auto id = idOf(slot.resource);
        if (!bound.insert(id).second) {
            throw std::invalid_argument("Import the same physical object only once");
        }
        slot.hold = api.resources()->acquire(id);
        validateInput(d, it->second, *slot.hold, api);
        slot.state = it->second.state;
    }
    try {
        for (size_t i = 0; i < slots_.size(); ++i) {
            auto& physical = allocation.slots[i];
            if (physical.external != invalid) {
                continue;
            }
            auto& slot = slots_[i];
            if (auto* b = std::get_if<hw::BufferDescriptor>(&physical.spec)) {
                slot.loan = pool.buffer(*b);
            } else {
                slot.loan = pool.texture(std::get<hw::TextureDescriptor>(physical.spec));
            }
            std::visit(
                [&](const auto& loan) {
                    slot.resource = loan.handle;
                    slot.state.initial = loan.previous;
                },
                *slot.loan
            );
            slot.hold = api.resources()->acquire(idOf(slot.resource));
        }
        for (const auto& p : plan_->order) {
            for (auto a : p.accesses) {
                if (graph.desc(a.node).type() != ResourceType::Image ||
                    p.descriptor.type != PassType::Compute) {
                    continue;
                }
                auto key = std::pair{a.node, a.range};
                if (views_.contains(key)) {
                    continue;
                }
                auto texture = std::get<hw::Texture>(slots_[allocation.lifetimes[a.node].slot].resource);
                views_.emplace(
                    key, api.createView({texture, uint32_t(a.range.offset), uint32_t(a.range.count)})
                );
            }
        }
        // Normalize final state for pool reuse and external handoff. Preserve an explicit contract.
        std::vector<BoundaryState> states;
        for (auto& slot : slots_) {
            states.push_back(slot.state);
        }
        for (auto b : plan_->barriers.last) {
            auto& state = states[b.slot];
            if (!state.final) {
                state.final = b.state;
            }
        }
        for (size_t i = 0; i < slots_.size(); ++i) {
            if (!states[i].final) {
                states[i].final = states[i].initial;
            }
            slots_[i].state.final = states[i].final;
        }
        barriers_ = BarrierPlanner::resolve(plan_->barriers, states);
        if (!singleBatch && (!api.idle() || !allocation.aliases.groups.empty())) {
            setup_ = api.submit();
        }
    } catch (...) {
        api.cancel(); // Also rolls back loans acquired in this recording.
        throw;
    }
}

std::vector<GraphOutput> GraphResources::outputs(const hw::Completion& ready) const {
    std::vector<GraphOutput> result;
    for (auto n : plan_->outputs) {
        auto& slot = slots_.at(plan_->allocation.lifetimes[n].slot);
        auto& graph = builder_->graph();
        result.push_back(
            {graph.nodes()[n].handle, slot.resource, graph.desc(n).contract, slot.state.final.value(), ready,
             slot.hold}
        );
    }
    return result;
}

void GraphResources::giveBack(hw::DriverApi& api, gpu::ResourcePool& pool, const hw::Completion& point) {
    bool submitted = point.done.valid();
    pipelines_.clear();
    const auto& done = submitted ? point : setup_;
    for (auto& slot : slots_) {
        if (slot.loan && setup_.done.valid()) {
            auto state = submitted ? slot.state.final : slot.state.initial;
            std::visit(
                [&](const auto& loan) { pool.release(loan, done, state.value_or(hw::Access::ComputeRead)); },
                *slot.loan
            );
        }
        slot.hold.reset();
    }
    std::exception_ptr failure;
    if (!views_.empty() && setup_.done.valid()) {
        try {
            for (auto& [key, view] : views_) {
                api.destroy(view);
            }
            api.submit();
        } catch (...) {
            failure = std::current_exception();
            api.cancel();
        }
    }
    for (auto& [handle, binding] : inputs_) {
        if (!binding.release) {
            continue;
        }
        bool used = false;
        auto state = binding.state.initial;
        for (size_t i = 0; submitted && i < slots_.size(); ++i) {
            if (plan_->allocation.slots[i].external == handle.id) {
                used = true;
                state = slots_[i].state.final;
            }
        }
        try {
            binding.release(used ? point : binding.state.ready, state);
        } catch (...) {
            if (!failure) {
                failure = std::current_exception();
            }
        }
    }
    inputs_.clear();
    if (failure) {
        std::rethrow_exception(failure);
    }
}

} // namespace heisenberg::RenderGraph
