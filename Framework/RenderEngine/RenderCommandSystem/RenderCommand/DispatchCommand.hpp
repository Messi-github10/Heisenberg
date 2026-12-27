#pragma once

#include "ResourceBindings.hpp"

namespace heisenberg::RenderCommandSystem {

struct DispatchCommand {
    hw::Pipeline pipeline;
    ResourceBindings bindings;
    ParameterRange constants;
    hw::Groups groups;
};

} // namespace heisenberg::RenderCommandSystem
