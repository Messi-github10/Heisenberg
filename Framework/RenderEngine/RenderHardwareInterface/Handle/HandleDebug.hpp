#pragma once
#include <ResourceSystem/Interface/Handle.hpp>
#include <map>
#include <string>

namespace heisenberg::RenderHardwareInterface {

struct HandleDebug {
    std::map<ResourceId, std::string> live;
    uint64_t allocated = 0, recycled = 0, invalid = 0, duplicateClose = 0;
    std::string describe(ResourceId id) const;
};

} // namespace heisenberg::RenderHardwareInterface
