#pragma once

#include <RenderEngine/RenderHardwareInterface/DriverApi/DescriptorSet.hpp>

namespace heisenberg::RenderCommandSystem {

namespace hw = heisenberg::RenderHardwareInterface;

struct ResourceBindings {
    size_t first = 0, count = 0;
};

struct ParameterRange {
    size_t offset = 0, length = 0;
};

} // namespace heisenberg::RenderCommandSystem
