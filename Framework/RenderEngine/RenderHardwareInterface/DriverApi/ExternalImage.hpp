#pragma once
#include <ResourceSystem/Interface/TextureDescriptor.hpp>
#include <memory>
#include <functional>
#include <exception>

namespace heisenberg::RenderHardwareInterface {

struct ImageLease {
    virtual ~ImageLease() = default;
};
struct ExternalImage {
    ExternalImage(TextureDescriptor d, std::shared_ptr<ImageLease> source, uint64_t version)
        : descriptor(d), lease(std::move(source)), generation(version) {}
    ExternalImage(ExternalImage&&) noexcept = default;
    ExternalImage& operator=(ExternalImage&&) noexcept = default;
    TextureDescriptor descriptor;
    std::shared_ptr<ImageLease> lease;
    uint64_t generation;
};

} // namespace heisenberg::RenderHardwareInterface
