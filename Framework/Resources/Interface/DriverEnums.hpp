#pragma once

#include <cstdint>

namespace heisenberg::RenderHardwareInterface {

enum class Format { R8, RGBA8, BGRA8, RGBA16F, RGBA32F, R32F };
enum class Usage : uint32_t { Sampled = 1, Storage = 2, Uniform = 4, CopySrc = 8, CopyDst = 16 };

constexpr Usage operator|(Usage a, Usage b) {
    return Usage(uint32_t(a) | uint32_t(b));
}

constexpr bool has(Usage a, Usage b) {
    return (uint32_t(a) & uint32_t(b)) == uint32_t(b);
}
enum class Stage { Compute };
enum class BindingType { StorageBuffer, UniformBuffer, StorageImage, SampledImage, CombinedSampler };
enum class Filter { Nearest, Linear };
enum class Address { Clamp, Repeat, Mirror };

} // namespace heisenberg::RenderHardwareInterface
