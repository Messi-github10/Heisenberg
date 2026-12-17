#include "CommandBuilder.hpp"
#include <algorithm>

namespace heisenberg::RenderCommandSystem {

CommandBuilder::CommandBuilder(CommandList& list, std::shared_ptr<const hw::HandleAllocator> resources,
                               const hw::DriverCapabilities& caps)
    : list_(list), resources_(std::move(resources)), caps_(caps) {
    if (!resources_) throw std::invalid_argument("Missing resource table");
    list_.requireRecording();
}

void CommandBuilder::dispatch(hw::Pipeline pipeline, hw::Extent work, hw::DescriptorSet bindings,
                              std::span<const std::byte> constants) {
    list_.requireRecording();
    std::ranges::sort(bindings, {}, &hw::Descriptor::slot);
    CommandValidator validator(list_.size(), *resources_, caps_);
    auto groups = validator.dispatch(pipeline, work, bindings, constants.size());
    list_.append(DispatchCommand{pipeline, {}, {}, groups}, validator.references(), bindings, constants);
}

void CommandBuilder::copy(CopyCommand command) {
    list_.requireRecording();
    CommandValidator validator(list_.size(), *resources_, caps_);
    validator.copy(command);
    list_.append(std::move(command), validator.references());
}

void CommandBuilder::draw(const DrawCommand& d) {
    list_.requireRecording();
    CommandValidator(list_.size(), *resources_, caps_).draw(d);
}

} // namespace heisenberg::RenderCommandSystem
