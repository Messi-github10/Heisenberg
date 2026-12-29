#pragma once

#include <RenderEngine/RenderEngine.hpp>

extern "C" {
#include <libplacebo/gpu.h>
#include <libplacebo/vulkan.h>
}

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace heisenberg::renderer {

struct RenderBackendAccess {
    // Diagnostic sample point immediately after GPU YUV unpack, before OCIO.
    static std::shared_ptr<AVFrame> readUnpacked(RenderEngine&, const VideoFrame&);
    static bool
    initialize(RenderEngine&, pl_gpu, pl_vulkan, ID3D11Device*, ID3D11DeviceContext*, std::string*);
};

} // namespace heisenberg::renderer
