#pragma once
#include <Common/VideoFrame.hpp>
#include "../Input/InputResolver.hpp"

namespace heisenberg::renderer::color {
// Compatibility is a property of the bitstream AND the final interpretation.
// Changing a tag cannot make a reconstruction-dependent base layer usable.
void checkBaseLayer(const VideoFrame&, ColorInputResolve&, bool traceFields);
} // namespace heisenberg::renderer::color
