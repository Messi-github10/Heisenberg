#include "DriverApi.hpp"

#include <algorithm>

namespace heisenberg::RenderHardwareInterface {
uint64_t DriverApi::bufferAlignment(Usage usage) const {
    uint64_t alignment = has(usage, Usage::Uniform) ? capabilities().uniformAlignment : 1;
    if (has(usage, Usage::Storage)) {
        alignment = std::max(alignment, capabilities().storageAlignment);
    }
    return alignment;
}

resource::gpu::UploadedTexture
DriverApi::uploadTexture(TextureDescriptor desc, std::string label, std::shared_ptr<const Bytes> data) {
    if (!data) {
        throw std::invalid_argument("Missing texture data");
    }
    const auto bytes = data->size();
    if (remaining() < 5) {
        throw std::length_error("Streaming requires five command slots");
    }
    try {
        auto staging = createBuffer({bytes, Usage::CopySrc | Usage::CopyDst}, "Streaming upload");
        auto texture = createTexture(desc, std::move(label));
        upload({staging, std::move(data)});
        copyToTexture({staging, texture, desc.format, {desc.size}});
        destroy(staging);
        return {texture, submit()};
    } catch (...) {
        cancel();
        throw;
    }
}
} // namespace heisenberg::RenderHardwareInterface
