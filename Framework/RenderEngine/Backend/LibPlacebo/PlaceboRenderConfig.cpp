#include "PlaceboRenderConfig.hpp"

namespace heisenberg::renderer {
pl_render_params placeboRenderParams(PlaceboPass pass) {
    auto params = pl_render_default_params;
    switch (pass) {
    case PlaceboPass::Unpack:
        // D3D11 and software inputs both preserve straight alpha and leave
        // transfer conversion to the same downstream OCIO input processor.
        params.disable_linear_scaling = true;
        params.background = PL_CLEAR_SKIP;
        params.border = PL_CLEAR_COLOR;
        params.background_transparency = 1.0f;
        break;
    case PlaceboPass::Normalize:
        // VideoNormalizer has already cleared the canvas to the range-specific black.
        params.background = PL_CLEAR_SKIP;
        params.border = PL_CLEAR_SKIP;
        params.background_transparency = 0.0f;
        params.corner_rounding = 0.0f;
        break;
    case PlaceboPass::Present:
    case PlaceboPass::Export:
        // Managed video arrives linear. Legacy paths already provide their
        // selected display encoding. Both scale in the declared source domain.
        params.disable_linear_scaling = true;
        break;
    }
    return params;
}
} // namespace heisenberg::renderer
