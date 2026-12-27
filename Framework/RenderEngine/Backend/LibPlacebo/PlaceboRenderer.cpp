//
// Created by NiceFold on 2026/6/30.
//

#include <Resources/Runtime/LibPlacebo/PlaceboSession.hpp>

#include "PlaceboRenderer.hpp"

#include <libplacebo/renderer.h>

#include <stdexcept>

namespace heisenberg {
namespace renderer {

struct PlaceboRenderer::Impl {
    resource::RendererLease renderer;
};

PlaceboRenderer::PlaceboRenderer(pl_gpu gpu) : impl_(std::make_unique<Impl>()) {
    impl_->renderer = resource::borrowRenderer(gpu);
    if (!impl_->renderer) {
        throw std::runtime_error("pl_renderer_create() failed");
    }
}

PlaceboRenderer::~PlaceboRenderer() = default;

bool PlaceboRenderer::render(const pl_frame* image, const pl_frame* target, PlaceboPass pass) {
    return render(impl_->renderer.get(), image, target, pass);
}

bool PlaceboRenderer::render(
    pl_renderer renderer,
    const pl_frame* image,
    const pl_frame* target,
    PlaceboPass pass
) {
    const auto params = placeboRenderParams(pass);
    return pl_render_image(renderer, image, target, &params);
}

} // namespace renderer
} // namespace heisenberg
