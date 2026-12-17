#pragma once

#include <RenderEngine/RenderGraph/GraphResources/GraphResourceDesc.hpp>
#include <cstdint>
#include <vector>

namespace heisenberg::ImageOperatorSystem {

namespace rg = heisenberg::RenderGraph;
namespace hw = heisenberg::RenderHardwareInterface;

struct TemporalRequirements {
    int32_t firstFrameOffset = 0;
    int32_t lastFrameOffset = 0;
    uint32_t warmupFrames = 0;
};

struct ImageRegion {
    int32_t x = 0, y = 0, width = 0, height = 0;
    constexpr bool operator==(const ImageRegion&) const = default;
};

struct RegionRequirements {
    uint32_t left = 0, top = 0, right = 0, bottom = 0;
};

struct ImageSpec {
    hw::TextureDescriptor texture;
    rg::ImageContract contract;
};

enum class CachePolicy { Disabled, InputsAndParameters, TemporalWindow };

struct ResolvedRequirements {
    std::vector<ImageSpec> inputs;
    std::vector<ImageSpec> outputs;
};

struct ImageRequirements {
    // One interval per logical input port, in definition order.
    std::vector<TemporalRequirements> temporalInputs;
    RegionRequirements region;
    std::string workingSpace; // Empty inherits the compositing space.
    CachePolicy cache = CachePolicy::InputsAndParameters;
    hw::Format format = hw::Format::RGBA16F;
    rg::AlphaMode alpha = rg::AlphaMode::Straight;

    // Same-resolution filters use the reference extent. The caller can plan
    // format, alpha and color conversions before supplying graph handles.
    ResolvedRequirements resolve(const ImageSpec& reference) const;
};

// Maps an output ROI to the input ROI needed by a spatial filter, clipped to
// the image bounds. Negative or empty regions are rejected by returning empty.
ImageRegion requiredInputRegion(ImageRegion output, RegionRequirements halo,
                                uint32_t imageWidth, uint32_t imageHeight);

} // namespace heisenberg::ImageOperatorSystem
