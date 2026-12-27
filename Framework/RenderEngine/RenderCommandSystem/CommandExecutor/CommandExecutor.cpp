#include "CommandExecutor.hpp"
#include "BindingState.hpp"

#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverApi.hpp>

namespace heisenberg::RenderCommandSystem {

namespace {
void copy(hw::DriverApi& api, const CopyCommand& cmd) {
    std::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, hw::CopyBuffer>) {
                api.copyBuffer(c);
            } else if constexpr (std::is_same_v<T, hw::CopyTexture>) {
                api.copyTexture(c);
            } else if constexpr (std::is_same_v<T, BufferToTexture>) {
                api.copyToTexture(c.layout);
            } else {
                api.copyToBuffer(c.layout);
            }
        },
        cmd
    );
}
} // namespace

ExecutionStats CommandExecutor::execute(PassContext pass, std::span<CommandList> lists) {
    auto& api = pass.driver;
    size_t available = api.remaining();
    // Reject an entire pass up front, leaving earlier passes in the stream intact.
    for (const auto& list : lists) {
        auto commands = list.storage().commands();
        if (commands.size() > available) {
            throw std::length_error("Insufficient batch capacity for pass " + std::to_string(pass.pass));
        }
        available -= commands.size();
        for (auto& ref : list.references_) {
            if (!api.valid(ref->id)) {
                throw std::invalid_argument(
                    "Foreign or cancelled resource in pass " + std::to_string(pass.pass)
                );
            }
        }
    }

    ExecutionStats stats;
    BindingState state; // The cache never spans passes or recording contexts.
    for (auto& list : lists) {
        const auto& storage = list.storage();
        for (const auto& command : storage.commands()) {
            if (auto* d = std::get_if<DispatchCommand>(&command)) {
                auto bindings = storage.bindings(d->bindings);
                auto constants = storage.parameters(d->constants);
                hw::Dispatch work{d->pipeline, d->groups};
                if (state.bind(d->pipeline, bindings)) {
                    work.descriptors.assign(bindings.begin(), bindings.end());
                    ++stats.bindings;
                } else {
                    work.reuseBindings = true;
                }
                work.pushConstants.assign(constants.begin(), constants.end());
                api.dispatch(std::move(work));
                ++stats.dispatches;
            } else if (auto* c = std::get_if<CopyCommand>(&command)) {
                copy(api, *c);
                ++stats.copies;
            } else {
                throw std::logic_error("Draw commands require graphics support");
            }
        }
    }
    for (auto& list : lists) {
        list.executed();
    }
    return stats;
}

} // namespace heisenberg::RenderCommandSystem
