//
// Created by NiceFold on 2026/6/30.
//

#include <Resources/Runtime/LibPlacebo/PlaceboSession.hpp>

#include "PlaceboRenderer.hpp"
#include "PlaceboHDR.hpp"

#include <libplacebo/renderer.h>

#include <stdexcept>
extern "C" {
#include <libplacebo/shaders/custom.h>
}

namespace heisenberg {
namespace renderer {

namespace {
// Binary16 texture stores (and packHalf2x16 on some backends) can truncate.
// Round normal mantissas to 10 bits with ties to even before the OCIO input.
// Half subnormals have a constant step of 2^-24. Preserve signed components.
const pl_hook nearestHalf = [] {
    pl_hook hook{};
    hook.stages = PL_HOOK_OUTPUT;
    hook.input = PL_HOOK_SIG_COLOR;
    hook.signature = 0x4265726746313655ULL;
    hook.hook = [](void*, const pl_hook_params* p) {
        pl_custom_shader shader{};
        shader.input = shader.output = PL_SHADER_SIG_COLOR;
        shader.body = R"glsl({
            uvec4 bits = floatBitsToUint(color);
            bits += uvec4(4095u) + ((bits >> 13u) & 1u);
            vec4 normal = uintBitsToFloat(bits & 0xffffe000u);
            vec4 subnormal = roundEven(color * 16777216.0) / 16777216.0;
            color = mix(normal, subnormal, lessThan(abs(color), vec4(1.0 / 16384.0)));
        })glsl";
        pl_hook_res result{};
        result.failed = !pl_shader_custom(p->sh, &shader);
        result.output = PL_HOOK_SIG_COLOR;
        result.sh = p->sh;
        result.rect = p->rect;
        result.repr = p->repr;
        result.color = p->color;
        result.components = p->components;
        return result;
    };
    return hook;
}();
const pl_hook* const hooks[]{&nearestHalf};
} // namespace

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

bool PlaceboRenderer::presentVideo(const pl_frame& src, const pl_frame& dst, const VideoOutput& video) {
    return renderVideo(impl_->renderer.get(), src, dst, PlaceboPass::Present, video);
}

bool PlaceboRenderer::render(const pl_frame* image, const pl_frame* target, PlaceboPass pass) {
    return render(impl_->renderer.get(), image, target, pass);
}

bool PlaceboRenderer::render(
    pl_renderer renderer,
    const pl_frame* image,
    const pl_frame* target,
    PlaceboPass pass
) {
    auto params = placeboRenderParams(pass);
    // RGB images with alpha may have a separate blending stage. Hooking that
    // path can disable the hook for later YUV frames on the same renderer.
    const bool precise = pass == PlaceboPass::Unpack && image && image->repr.bits.color_depth > 8 &&
                         image->repr.sys != PL_COLOR_SYSTEM_RGB;
    if (precise) {
        params.hooks = hooks;
        params.num_hooks = 1;
    }
    if (!pl_render_image(renderer, image, target, &params)) {
        return false;
    }
    if (precise && (pl_renderer_get_errors(renderer).errors & PL_RENDER_ERR_HOOKS)) {
        // Avoid silently changing rounding policy on a reused renderer.
        pl_render_errors failed{};
        failed.errors = PL_RENDER_ERR_HOOKS;
        pl_renderer_reset_errors(renderer, &failed);
        return false;
    }
    return true;
}

} // namespace renderer
} // namespace heisenberg
