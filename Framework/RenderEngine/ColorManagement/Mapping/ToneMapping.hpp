#pragma once
#include <cstddef>
#include "../Output/OutputTarget.hpp"

namespace heisenberg::renderer::color {
enum class SurfaceEncoding { Sdr, Pq, Hlg, ScRgb };

struct ToneMapping {
    static constexpr float signalPeak = 10000;
    static constexpr float sdrPeak = 100;
    static constexpr float hlgPeak = 1000;
    float peak;
    bool bt2390;
};

ToneMapping toneMapping(SurfaceEncoding, VideoOutput);
void mapDisplaySpline(float* nits, std::size_t count, float sourcePeak, float targetPeak);
} // namespace heisenberg::renderer::color
