#pragma once

#include <RenderEngine/RenderCommandSystem/RenderCommand/ResourceBindings.hpp>

#include <span>
#include <algorithm>

namespace heisenberg::RenderCommandSystem {

class BindingState {
  public:
    // Descriptors are sorted by slot. Buffer offsets and lengths participate
    // in equality, including offsets of dynamic ring slices.
    bool bind(hw::Pipeline pipeline, std::span<const hw::Descriptor> next) {
        if (pipeline_ == pipeline && std::ranges::equal(bindings_, next)) {
            return false;
        }
        pipeline_ = pipeline;
        bindings_ = next;
        return true;
    }

  private:
    hw::Pipeline pipeline_;
    std::span<const hw::Descriptor> bindings_;
};

} // namespace heisenberg::RenderCommandSystem
