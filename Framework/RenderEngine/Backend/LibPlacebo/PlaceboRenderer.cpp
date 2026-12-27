#include <ResourceSystem/Runtime/LibPlacebo/PlaceboSession.hpp>
//
// Created by NiceFold on 2026/6/30.
//

#include "PlaceboRenderer.hpp"
#include <libplacebo/renderer.h>
#include <stdexcept>

namespace heisenberg {
namespace renderer {

struct PlaceboRenderer::Impl {
    resource::RendererLease renderer;
};

PlaceboRenderer::PlaceboRenderer(pl_gpu gpu)
    : impl_(std::make_unique<Impl>()) {
    impl_->renderer = resource::borrowRenderer(gpu);
    if (!impl_->renderer) {
        throw std::runtime_error("pl_renderer_create() failed");
    }
}

PlaceboRenderer::~PlaceboRenderer() = default;

bool PlaceboRenderer::render(const pl_frame* image, const pl_frame* target,
                          const pl_render_params* params) {
    if (!params) {
        params = &pl_render_default_params;
    }
    return pl_render_image(impl_->renderer.get(), image, target, params);
}

} // namespace renderer
} // namespace heisenberg
