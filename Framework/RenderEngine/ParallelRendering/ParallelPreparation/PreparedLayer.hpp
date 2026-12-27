#pragma once

#include "PassRequirements.hpp"

#include <Models/BlendMode.hpp>
#include <Models/LayerGeometry.hpp>

#include <memory>

namespace heisenberg::ParallelRendering {

struct PreparedLayer {
    size_t order = 0;
    uint64_t pass = 0;
    std::optional<size_t> layer;
    SampledClipAppearance appearance;
    BlendMode blendMode = BlendMode::Normal;
    LayerGeometry geometry;
    double edgeRounding = 0, edgeSoftness = 0;
    hw::Extent input, output;
    hw::Bytes parameters;
    PassRequirements requirements;
    std::vector<std::string> diagnostics;
    std::shared_ptr<const PreparedClipAppearance> sampler;
};

} // namespace heisenberg::ParallelRendering
