#pragma once

#include <cstdint>

namespace heisenberg {
struct VideoDeviceIdentity {
    uint64_t generation = 0, adapter = 0;
    bool valid = false;
};
} // namespace heisenberg
