#pragma once
#include <RenderEngine/RenderHardwareInterface/DriverApi/Program.hpp>
#include <string_view>

namespace heisenberg::RenderHardwareInterface {

ProgramDescriptor imageOperatorProgram(std::string_view id);

} // namespace heisenberg::RenderHardwareInterface
