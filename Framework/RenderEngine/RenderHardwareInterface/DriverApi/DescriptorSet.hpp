#pragma once

#include <Resources/Interface/DriverTypes.hpp>

#include <variant>

namespace heisenberg::RenderHardwareInterface {

struct BufferRange {
    Buffer buffer;
    uint64_t offset, size;
    bool operator==(const BufferRange&) const = default;
};

struct ImageBinding {
    View view;
    Sampler sampler{};
    bool operator==(const ImageBinding&) const = default;
};

struct Descriptor {
    uint32_t slot;
    std::variant<BufferRange, ImageBinding> resource;
    bool operator==(const Descriptor&) const = default;
};

using DescriptorSet = std::vector<Descriptor>;

struct Dispatch {
    Pipeline pipeline;
    Groups groups;
    DescriptorSet descriptors;
    Bytes pushConstants;
    bool reuseBindings = false;
};

} // namespace heisenberg::RenderHardwareInterface
