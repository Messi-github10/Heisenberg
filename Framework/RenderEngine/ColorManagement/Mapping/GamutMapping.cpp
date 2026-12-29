#include "GamutMapping.hpp"

namespace heisenberg::renderer::color {
// scRGB uses extended (including negative) Rec.709 coordinates. Compressing to
// the unit Rec.709 cube would discard colors the compositor can still display.
bool compressGamut(SurfaceEncoding target) {
    return target == SurfaceEncoding::Sdr;
}
} // namespace heisenberg::renderer::color
