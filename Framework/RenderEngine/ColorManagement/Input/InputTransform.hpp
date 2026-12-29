#pragma once
#include <Models/ColorSettings.hpp>
#include <Common/VideoFrame.hpp>
#include "../Core/ColorConfiguration.hpp"

namespace heisenberg::renderer::color {
struct LayerInput {
    ColorInputResolve selection;
    std::shared_ptr<AVFrame> pixels;
    double gain = 1;
    std::string linearPrimaries;
    bool scene = false;
};

LayerInput resolveLayer(
    const ColorConfiguration&,
    const VideoFrame&,
    const ColorSettings*,
    const std::string& media,
    ClipType type,
    std::string overrideSpace = {}
);
} // namespace heisenberg::renderer::color
