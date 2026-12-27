#include "CommandStorage.hpp"

#include <stdexcept>

namespace heisenberg::RenderCommandSystem {

std::span<const hw::Descriptor> CommandStorage::bindings(ResourceBindings r) const {
    if (r.first > bindings_.size() || r.count > bindings_.size() - r.first) {
        throw std::out_of_range("Command binding table");
    }
    return std::span(bindings_).subspan(r.first, r.count);
}

std::span<const std::byte> CommandStorage::parameters(ParameterRange r) const {
    if (r.offset > parameters_.size() || r.length > parameters_.size() - r.offset) {
        throw std::out_of_range("Command parameter snapshot");
    }
    return std::span(parameters_).subspan(r.offset, r.length);
}

void CommandStorage::append(
    RenderCommand command,
    std::span<const hw::Descriptor> bindings,
    std::span<const std::byte> parameters
) {
    auto oldBindings = bindings_.size();
    auto oldBytes = parameters_.size();
    try {
        if (auto* d = std::get_if<DispatchCommand>(&command)) {
            d->bindings = {oldBindings, bindings.size()};
            bindings_.insert(bindings_.end(), bindings.begin(), bindings.end());
            if (!parameters.empty()) {
                constexpr size_t alignment = 16;
                size_t padding = (alignment - oldBytes % alignment) % alignment;
                parameters_.resize(oldBytes + padding);
                d->constants = {parameters_.size(), parameters.size()};
                parameters_.insert(parameters_.end(), parameters.begin(), parameters.end());
            }
        }
        commands_.push_back(std::move(command));
    } catch (...) {
        bindings_.resize(oldBindings);
        parameters_.resize(oldBytes);
        throw;
    }
}

void CommandStorage::clear() {
    commands_.clear();
    bindings_.clear();
    parameters_.clear();
}

} // namespace heisenberg::RenderCommandSystem
