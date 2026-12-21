#pragma once
#include <RenderEngine/RenderHardwareInterface/DriverApi/Program.hpp>
#include <string_view>
#include <filesystem>

namespace heisenberg::effects { struct GpuProgram; }

namespace heisenberg::RenderHardwareInterface {

std::string_view operatorBackend();
ProgramDescriptor colorProgram(const effects::GpuProgram&, Format output);

ProgramDescriptor manifestProgram(const std::filesystem::path&, std::vector<Binding>,
                                  uint32_t uniformSize, std::string_view resources);
void validateOperatorProgram(const ProgramDescriptor&);

ProgramDescriptor imageOperatorProgram(std::string_view id);

} // namespace heisenberg::RenderHardwareInterface
