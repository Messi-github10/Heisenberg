#pragma once
#include "OutputTarget.hpp"
#include <Models/ColorSettings.hpp>

namespace heisenberg::renderer::color {
inline constexpr double kWorkingToNorm = 100.0 / 203.0;
inline constexpr auto kLinearVideo = "Linear Rec.2020";
ColorOutputRequest videoOutput(const ColorSettings&, bool preview);
} // namespace heisenberg::renderer::color
