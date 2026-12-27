#pragma once

#include <RenderEngine/RenderCommandSystem/RenderCommand/RenderCommand.hpp>

#include <span>

namespace heisenberg::RenderCommandSystem {

class CommandStorage {
  public:
    std::span<const RenderCommand> commands() const {
        return commands_;
    }

    std::span<const hw::Descriptor> bindings(ResourceBindings range) const;
    std::span<const std::byte> parameters(ParameterRange range) const;

  private:
    friend class CommandList;
    void append(RenderCommand, std::span<const hw::Descriptor>, std::span<const std::byte>);
    void clear();
    std::vector<RenderCommand> commands_;
    hw::DescriptorSet bindings_;
    hw::Bytes parameters_;
};

} // namespace heisenberg::RenderCommandSystem
