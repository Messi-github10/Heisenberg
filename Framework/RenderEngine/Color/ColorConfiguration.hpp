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

enum class InputSelectionSource { Override, Metadata, Fallback };
struct ColorInputResolve {
    VideoSpec observedMetadata;
    std::string overrideSpace;
    std::string colorSpace;
    InputSelectionSource source = InputSelectionSource::Fallback;
    std::vector<std::string> diagnostics;
};

using GpuLut = effects::GpuLut;
using GpuProgram = effects::GpuProgram;

inline constexpr size_t kProgramCacheCapacity = 16;
class ColorProcessor {
public:
    ColorProcessor();
    ~ColorProcessor();
    ColorProcessor(const ColorProcessor&);
    ColorProcessor& operator=(const ColorProcessor&);
    explicit operator bool() const;
    // CPU reference only: never used as a GPU execution fallback. Alpha preserved.
    void applyRGBA(float* pixels, size_t pixelCount) const;
    GpuProgram gpuProgram() const;
    // Shared immutable shader/LUT snapshot; dynamic UBO values are read by
    // its uniformUpdate callback at execution time without copying LUTs.
    std::shared_ptr<const GpuProgram> gpuProgramSnapshot() const;
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
    friend class ColorConfiguration;
};

// Immutable OCIO configuration with a CPU-side processor and program cache.
class ColorConfiguration {
public:
    explicit ColorConfiguration(const std::string& configId = kConfigId);
    ~ColorConfiguration();
    ColorConfiguration(const ColorConfiguration&) = delete;
    ColorConfiguration& operator=(const ColorConfiguration&) = delete;
    // Policy 1 preserves scene-referred legacy mappings; policy 2 interprets
    // ordinary SDR video as finished, display-referred material. Overrides win.
    ColorInputResolve resolveInput(const VideoSpec& metadata,
                                  const std::string& overrideSpace = {},
                                  int inputPolicyVersion = 2) const;
    ColorProcessor processor(const std::string& source, const std::string& destination) const;
    // A file LUT operates in its declared grading domain; caller brackets it
    // with ACEScg <-> ACEScct when that is the LUT's input/output encoding.
    ColorProcessor lutProcessor(const std::string& filename) const;
    ColorProcessor lutProcessor(uint32_t size,
        const std::vector<std::array<float, 3>>& samples,
        const std::array<float, 3>& domainMin,
        const std::array<float, 3>& domainMax) const;
    ColorProcessor displayProcessor(const std::string& source = kWorkingSpace,
        const std::string& display = kPreviewDisplay, const std::string& view = kOutputView) const;
    std::vector<std::string> colorSpaces() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace heisenberg::renderer::color
