#pragma once
#include "DriverTypes.hpp"
#include <string>

namespace heisenberg::RenderHardwareInterface {

struct Binding { uint32_t slot; BindingType type; };
struct ProgramDescriptor {
    std::vector<uint32_t> code;
    std::vector<Binding> bindings;
    std::string entry = "main";
    Stage stage = Stage::Compute;
};

} // namespace heisenberg::RenderHardwareInterface
