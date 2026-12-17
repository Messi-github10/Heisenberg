#pragma once
#include "DriverTypes.hpp"
#include <variant>

namespace heisenberg::RenderHardwareInterface {

struct BufferRange { Buffer buffer; uint64_t offset, size; };
struct ImageBinding { View view; Sampler sampler{}; };
struct Descriptor { uint32_t slot; std::variant<BufferRange, ImageBinding> resource; };
using DescriptorSet = std::vector<Descriptor>;
struct Dispatch { Pipeline pipeline; Groups groups; DescriptorSet descriptors; };

} // namespace heisenberg::RenderHardwareInterface
