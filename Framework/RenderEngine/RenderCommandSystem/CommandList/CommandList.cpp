#include "CommandList.hpp"

#include <stdexcept>

namespace heisenberg::RenderCommandSystem {

void CommandList::requireRecording() const {
    if (state_ != State::Recording) {
        throw std::logic_error("Command list is not recording");
    }
}

void CommandList::append(
    RenderCommand command,
    std::span<const ResourceReference> refs,
    std::span<const hw::Descriptor> bindings,
    std::span<const std::byte> params
) {
    requireRecording();
    if (!references_.empty() && !refs.empty() && references_.front()->id.owner != refs.front()->id.owner) {
        throw std::invalid_argument("Mixed devices in command list");
    }
    const auto count = references_.size();
    references_.insert(references_.end(), refs.begin(), refs.end());
    try {
        storage_.append(std::move(command), bindings, params);
    } catch (...) {
        references_.resize(count);
        throw;
    }
}

const CommandStorage& CommandList::storage() const {
    if (state_ != State::Sealed) {
        throw std::logic_error("Expected sealed command list");
    }
    return storage_;
}

void CommandList::seal() {
    requireRecording();
    state_ = State::Sealed;
}

void CommandList::executed() {
    references_.clear();
    state_ = State::Executed;
}

void CommandList::cancel() {
    if (state_ == State::Executed) {
        throw std::logic_error("Commands already transferred to driver");
    }
    references_.clear();
    storage_.clear();
    state_ = State::Cancelled;
}

void CommandList::reset() {
    if (state_ == State::Sealed || (state_ == State::Recording && size())) {
        throw std::logic_error("Execute or cancel before resetting a command list");
    }
    storage_.clear();
    state_ = State::Recording;
}

} // namespace heisenberg::RenderCommandSystem
