#pragma once

#include "CommandValidator.hpp"

namespace heisenberg::RenderCommandSystem {

class CommandBuilder {
  public:
    CommandBuilder(
        CommandList& list,
        std::shared_ptr<const hw::HandleAllocator> resources,
        const hw::DriverCapabilities& caps
    );
    void dispatch(
        hw::Pipeline,
        hw::Extent work,
        hw::DescriptorSet bindings = {},
        std::span<const std::byte> constants = {}
    );
    void copy(CopyCommand);
    void draw(const DrawCommand&);

  private:
    CommandList& list_;
    std::shared_ptr<const hw::HandleAllocator> resources_;
    hw::DriverCapabilities caps_;
};

} // namespace heisenberg::RenderCommandSystem
