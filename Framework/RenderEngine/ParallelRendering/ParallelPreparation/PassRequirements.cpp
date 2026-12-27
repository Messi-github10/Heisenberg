#include "PassRequirements.hpp"

#include <algorithm>
#include <set>
#include <stdexcept>

namespace heisenberg::ParallelRendering {

PassRequirements PassRequirements::extract(
    const OperatorDescriptor& op,
    hw::Extent input,
    hw::Extent output,
    hw::Format format,
    size_t bytes
) {
    PassRequirements result{op.pipeline, op.layout, {}, bytes};
    std::set<uint32_t> slots;
    for (auto binding : op.layout) {
        if (!slots.insert(binding.slot).second) {
            throw std::invalid_argument("Duplicate operator binding");
        }
    }
    for (const auto& port : op.images) {
        auto binding = std::ranges::find(op.layout, port.slot, &hw::Binding::slot);
        if (binding == op.layout.end() || !slots.erase(port.slot)) {
            throw std::invalid_argument("Missing or duplicate image binding");
        }
        bool read = port.access == hw::Access::ComputeRead;
        bool storage = binding->type == hw::BindingType::StorageImage;
        bool sampled = binding->type == hw::BindingType::SampledImage ||
                       binding->type == hw::BindingType::CombinedSampler;
        if ((!storage && !(sampled && read)) || (!read && port.access != hw::Access::ComputeWrite &&
                                                 port.access != hw::Access::ComputeReadWrite)) {
            throw std::invalid_argument("Incompatible image access");
        }
        auto size = port.extent.value_or(read ? input : output);
        if (!size.width || !size.height || !size.depth) {
            throw std::invalid_argument("Empty image requirement");
        }
        result.images.push_back(
            {port.slot, port.format.value_or(format), size, port.access,
             storage ? hw::Usage::Storage : hw::Usage::Sampled}
        );
    }
    return result;
}

} // namespace heisenberg::ParallelRendering
