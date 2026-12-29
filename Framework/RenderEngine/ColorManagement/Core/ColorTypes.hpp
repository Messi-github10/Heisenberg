#pragma once

#include <Common/VideoSpec.hpp>
#include <Common/GpuProgram.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace heisenberg::renderer::color {

inline constexpr const char* kConfigId = "studio-config-v4.0.0_aces-v2.0_ocio-v2.5";
inline constexpr const char* kWorkingSpace = "ACEScg";
inline constexpr const char* kGradingSpace = "ACEScct";
inline constexpr const char* kPreviewDisplay = "sRGB - Display";
inline constexpr const char* kExportDisplay = "Rec.1886 Rec.709 - Display";
inline constexpr const char* kColorimetricView = "Un-tone-mapped";
inline constexpr const char* kAcesOutputView = "ACES 2.0 - SDR 100 nits (Rec.709)";
inline constexpr const char* kOutputView = kColorimetricView;

using GpuLut = effects::GpuLut;
using GpuProgram = effects::GpuProgram;

inline constexpr size_t kProgramCacheCapacity = 16;

} // namespace heisenberg::renderer::color
