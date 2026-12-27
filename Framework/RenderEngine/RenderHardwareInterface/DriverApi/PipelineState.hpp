#pragma once
#include <ResourceSystem/Interface/DriverTypes.hpp>
#include <utility>

namespace heisenberg::RenderHardwareInterface {

struct PipelineState {
    Program program;
    std::vector<std::pair<uint32_t, uint32_t>> constants;
    auto operator<=>(const PipelineState&) const = default;
};

} // namespace heisenberg::RenderHardwareInterface
