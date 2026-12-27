#pragma once

#include "DispatchCommand.hpp"
#include "DrawCommand.hpp"
#include "CopyCommand.hpp"

namespace heisenberg::RenderCommandSystem {

using RenderCommand = std::variant<DispatchCommand, DrawCommand, CopyCommand>;

} // namespace heisenberg::RenderCommandSystem
