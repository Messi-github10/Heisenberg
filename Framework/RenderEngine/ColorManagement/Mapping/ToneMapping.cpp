#include "ToneMapping.hpp"
#include <algorithm>
#include <cmath>

namespace heisenberg::renderer::color {
ToneMapping toneMapping(SurfaceEncoding encoding, VideoOutput video) {
    return {
        encoding == SurfaceEncoding::Sdr   ? ToneMapping::sdrPeak
        : encoding == SurfaceEncoding::Hlg ? ToneMapping::hlgPeak
                                           : video.peakNits,
        video.bt2390
    };
}

// This is the curve for a single libplacebo tone LUT. Never apply it to source
// pixels before compositing or again after encoding. The display-referred
// segment retains unit slope through 82% of the target peak. Reserve 9%
// (about 9 limited-range SDR codes) for highlights above diffuse white.
// The cubic Hermite segment joins identity to the log tail with matching
// slopes. The shoulder shrinks continuously as the two peaks converge.
void mapDisplaySpline(float* nits, std::size_t count, float sourcePeak, float targetPeak) {
    if (!(sourcePeak > targetPeak && targetPeak > 0)) {
        return;
    }
    const double span = std::log(double(sourcePeak) / targetPeak);
    const double reserve = 0.09 * std::min(1.0, span);
    const double slope = reserve / span;
    const double knee = 1 - 2 * reserve;
    for (std::size_t i = 0; i < count; ++i) {
        const double x = double(nits[i]) / targetPeak;
        if (x <= knee) {
            continue;
        }
        if (x >= 1) {
            nits[i] = float(targetPeak * std::min(1.0, 1 - reserve + slope * std::log(x)));
        } else {
            const double t = (x - knee) / (2 * reserve);
            // Hermite knots (knee, knee, 1) and (1, 1-reserve, slope).
            nits[i] = float(targetPeak * (x - reserve * t * t * (1 + 2 * slope * (1 - t))));
        }
    }
}
} // namespace heisenberg::renderer::color
