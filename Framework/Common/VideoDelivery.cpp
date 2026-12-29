#include "VideoDelivery.hpp"

namespace heisenberg {
std::string VideoDelivery::error() const {
    if (standard != VideoStandard::Hdr10) {
        if (standard != VideoStandard::Pq && standard != VideoStandard::Hlg && hdr()) {
            return "Dynamic HDR generation is unavailable";
        }
        return mastering || verified ? "Static HDR10 metadata requires HDR10 delivery" : "";
    }
    if (!verified || !mastering || !mastering->chromaticities || !mastering->minNits || !mastering->maxNits ||
        !mastering->maxCll || !mastering->maxFall) {
        return "HDR10 requires verified mastering primaries, white point, luminance, MaxCLL and MaxFALL";
    }
    const auto& m = *mastering;
    if (!(*m.minNits >= 0 && *m.minNits < *m.maxNits && *m.maxNits <= 10000 && *m.maxFall > 0 &&
          *m.maxFall <= *m.maxCll && *m.maxCll <= 10000)) {
        return "Invalid HDR10 luminance or light levels";
    }
    const auto& p = *m.chromaticities;
    for (int i = 0; i < 8; i += 2) {
        if (!(p[i] > 0 && p[i + 1] > 0 && p[i] + p[i + 1] <= 1.000001)) {
            return "Invalid HDR10 chromaticities";
        }
    }
    // Validate the triangle and require the white point to lie inside it.
    const auto cross = [&](int a, int b) {
        return (p[b] - p[a]) * (p[7] - p[a + 1]) - (p[b + 1] - p[a + 1]) * (p[6] - p[a]);
    };
    const auto rg = cross(0, 2), gb = cross(2, 4), br = cross(4, 0);
    if (!((rg > 0 && gb > 0 && br > 0) || (rg < 0 && gb < 0 && br < 0))) {
        return "Invalid HDR10 primaries or white point outside mastering gamut";
    }
    return {};
}
} // namespace heisenberg
