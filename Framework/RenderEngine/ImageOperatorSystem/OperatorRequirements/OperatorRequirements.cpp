#include "OperatorRequirements.hpp"

#include <algorithm>

namespace heisenberg::ImageOperatorSystem {

ResolvedRequirements ImageRequirements::resolve(const ImageSpec& reference) const {
    auto spec = reference;
    if (!workingSpace.empty()) {
        spec.contract.colorSpace = workingSpace;
    }
    spec.contract.alpha = alpha;
    spec.texture.format = format;
    spec.texture.size.depth = 1;
    spec.texture.levels = 1;
    spec.texture.dedicated = false;
    spec.texture.usage = hw::Usage::Sampled;
    ResolvedRequirements result;
    result.inputs.assign(temporalInputs.size(), spec);
    spec.texture.usage = hw::Usage::Storage | hw::Usage::Sampled;
    result.outputs.push_back(spec);
    return result;
}

ImageRegion
requiredInputRegion(ImageRegion output, RegionRequirements halo, uint32_t imageWidth, uint32_t imageHeight) {
    if (output.x < 0 || output.y < 0 || output.width <= 0 || output.height <= 0 ||
        uint32_t(output.x) >= imageWidth || uint32_t(output.y) >= imageHeight || imageWidth > INT32_MAX ||
        imageHeight > INT32_MAX) {
        return {};
    }
    const auto left = std::max<int64_t>(0, int64_t(output.x) - halo.left);
    const auto top = std::max<int64_t>(0, int64_t(output.y) - halo.top);
    const auto right = std::min<int64_t>(imageWidth, int64_t(output.x) + int64_t(output.width) + halo.right);
    const auto bottom =
        std::min<int64_t>(imageHeight, int64_t(output.y) + int64_t(output.height) + halo.bottom);
    if (right <= left || bottom <= top) {
        return {};
    }
    return {int32_t(left), int32_t(top), int32_t(right - left), int32_t(bottom - top)};
}

} // namespace heisenberg::ImageOperatorSystem
