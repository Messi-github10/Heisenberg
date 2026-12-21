#pragma once
#include "../../OperatorExpansion/ImageOperator.hpp"
#include <array>

namespace heisenberg::ImageOperatorSystem {

struct LayerParameters {
    std::array<float, 4> sourceX, sourceY;
    float opacity;
    int32_t mode;
    int32_t affine;
    int32_t premultiplied;
};

struct LayerMask {
    std::array<float, 4> box; // center and half size, in source pixels
    float radius, feather;
};

rg::GraphResourceHandle prepareLayer(const ExpansionContext&, rg::GraphResourceHandle source,
                                     ImageSpec spec, const LayerMask&, uint32_t width, uint32_t height);
rg::GraphResourceHandle compositeLayer(const ExpansionContext&, rg::GraphResourceHandle canvas,
                                       rg::GraphResourceHandle layer, const ImageSpec& target,
                                       const LayerParameters&);

} // namespace heisenberg::ImageOperatorSystem
