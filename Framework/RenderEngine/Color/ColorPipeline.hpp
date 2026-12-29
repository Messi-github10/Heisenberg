#pragma once
// Compatibility for native callers that submit individual Vulkan passes.
#include <RenderEngine/Backend/OpenColorIO/OcioGpuPass.hpp>
#include <RenderEngine/Backend/OpenColorIO/OcioGpuPipeline.hpp>

namespace heisenberg::renderer::color {
using ColorPipeline = OcioGpuPipeline;
}
