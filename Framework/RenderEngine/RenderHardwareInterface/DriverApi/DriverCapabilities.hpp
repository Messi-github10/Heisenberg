#pragma once
#include "DriverTypes.hpp"
#include <string>

namespace heisenberg::RenderHardwareInterface {

struct FormatSupport { Format format; Usage usage; bool linearFilter; };
struct DriverCapabilities {
    std::string device;
    bool timelineSemaphore = false;
    uint32_t max2D = 0, max3D = 0;
    Groups maxGroups;
    std::vector<FormatSupport> formats;
};

} // namespace heisenberg::RenderHardwareInterface
