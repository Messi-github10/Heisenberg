#pragma once

#include <cstdint>

namespace heisenberg::ImageOperatorSystem {

struct TemporalRequirements {
    int32_t firstFrameOffset = 0;
    int32_t lastFrameOffset = 0;
    uint32_t warmupFrames = 0;
};

} // namespace heisenberg::ImageOperatorSystem
