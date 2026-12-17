#pragma once
#include "TransientResource.hpp"

namespace heisenberg::GpuResourceManagement {

struct AliasGroup {
    uint64_t size, alignment;
    uint32_t memoryTypes;
    std::vector<uint32_t> occupants;
};
struct AliasBinding { uint32_t resource, group; uint64_t offset; };
struct AliasSwitch { uint32_t previous, next; PassDependency barrier; };
struct AliasingPlan {
    std::vector<AliasGroup> groups;
    std::vector<AliasBinding> bindings;
    std::vector<AliasSwitch> switches;
};

} // namespace heisenberg::GpuResourceManagement
