#pragma once

#include "DriverEnums.hpp"
#include "HandleTypes.hpp"

#include <vector>
#include <cstddef>

namespace heisenberg::RenderHardwareInterface {

struct Extent {
    uint32_t width = 1, height = 1, depth = 1;
};

struct Offset {
    uint32_t x = 0, y = 0, z = 0;
};

struct Region {
    Extent extent;
    Offset offset;
    uint32_t mip = 0;
};

struct Groups {
    uint32_t x = 1, y = 1, z = 1;
};

using Bytes = std::vector<std::byte>;

} // namespace heisenberg::RenderHardwareInterface
