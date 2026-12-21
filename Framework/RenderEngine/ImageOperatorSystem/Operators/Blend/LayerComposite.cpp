#include "LayerComposite.hpp"

namespace heisenberg::ImageOperatorSystem {

rg::GraphResourceHandle prepareLayer(const ExpansionContext& c, rg::GraphResourceHandle source,
                                     ImageSpec spec, const LayerMask& mask, uint32_t width, uint32_t height) {
    static_assert(sizeof(LayerMask) == 24);
    spec.contract.alpha = rg::AlphaMode::Premultiplied;
    spec.texture.usage = hw::Usage::Storage | hw::Usage::Sampled;
    auto result = c.compute("Crop and premultiply", "mask.crop", {source}, spec,
                            std::as_bytes(std::span{&mask, 1}));
    // Downsample on each shrinking axis before affine sampling. Filtering
    // premultiplied pixels prevents invisible RGB from bleeding across edges.
    auto& size = spec.texture.size;
    if (width < size.width) {
        size.width = width;
        result = c.compute("Horizontal prefilter", "transform.resize", {result}, spec);
    }
    if (height < size.height) {
        size.height = height;
        result = c.compute("Vertical prefilter", "transform.resize", {result}, spec);
    }
    return result;
}

rg::GraphResourceHandle compositeLayer(const ExpansionContext& c, rg::GraphResourceHandle canvas,
                                       rg::GraphResourceHandle layer, const ImageSpec& target,
                                       const LayerParameters& params) {
    static_assert(sizeof(LayerParameters) == 48);
    return c.compute("Composite layer", "blend.layer", {canvas, layer}, target,
                     std::as_bytes(std::span{&params, 1}));
}

} // namespace heisenberg::ImageOperatorSystem
