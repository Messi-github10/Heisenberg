//
// Created by NiceFold on 2026/6/30.
//

#include "PlaceboRenderer.hpp"
#include <libplacebo/renderer.h>
#include <stdexcept>

namespace heisenberg {
namespace renderer {

struct PlaceboRenderer::Impl {
    pl_renderer renderer = nullptr;
};

PlaceboRenderer::PlaceboRenderer(pl_gpu gpu)
    : impl_(std::make_unique<Impl>()) {
    impl_->renderer = pl_renderer_create(nullptr, gpu);
    if (!impl_->renderer) {
        throw std::runtime_error("pl_renderer_create() failed");
    }
}

PlaceboRenderer::~PlaceboRenderer() {
    if (impl_->renderer) {
        pl_renderer_destroy(&impl_->renderer);
    }
}

bool PlaceboRenderer::render(const pl_frame* image, const pl_frame* target,
                          const pl_render_params* params) {
    if (!params) {
        params = &pl_render_default_params;
    }
    return pl_render_image(impl_->renderer, image, target, params);
}

} // namespace renderer
} // namespace heisenberg
