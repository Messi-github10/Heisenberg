#pragma once

#include "Device/DeviceSelector.hpp"

namespace heisenberg::resource {
struct ResourceConfig {
    uint64_t cpuLimit = 2ull << 30, cacheLimit = 128ull << 20, gpuLimit = UINT64_MAX;
    uint64_t encodeSlots = UINT64_MAX, renderSlots = UINT64_MAX, decodeSlots = UINT64_MAX;
    Role decode{}, render{};
    bool host = true;
    std::chrono::milliseconds interval{1000};
};
} // namespace heisenberg::resource
