#pragma once
#include "DriverTypes.hpp"
#include <string>
#include <RenderEngine/GpuResourceManagement/MemoryAllocator/AllocationStats.hpp>

namespace heisenberg::RenderHardwareInterface {

struct FormatSupport { Format format; Usage usage; bool linearFilter; };
struct DriverCapabilities {
    std::string device;
    bool timelineSemaphore = false;
    uint32_t max2D = 0, max3D = 0;
    Groups maxGroups;
    std::vector<FormatSupport> formats;
    GpuResourceManagement::StatsReader readStats;
    uint64_t uniformAlignment = 1, storageAlignment = 1;
    Groups maxLocalSize{};
    uint32_t maxInvocations = 1, maxPushConstantBytes = 0;
    uint64_t maxUniformRange = 0, maxStorageRange = 0;
};

} // namespace heisenberg::RenderHardwareInterface
