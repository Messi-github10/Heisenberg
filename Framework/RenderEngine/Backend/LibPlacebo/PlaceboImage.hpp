#pragma once

#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanInterop.hpp>
extern "C" {
#include <libplacebo/vulkan.h>
}

namespace heisenberg::RenderHardwareInterface {
// Caller keeps the provider and texture alive until the submitted batch completes.
ExternalImage borrowPlacebo(pl_gpu, pl_tex, Format, Usage, uint64_t generation);

} // namespace heisenberg::RenderHardwareInterface
