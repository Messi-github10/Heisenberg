#include "PlaceboHDR.hpp"
#include <RenderEngine/ColorManagement/Mapping/GamutMapping.hpp>

namespace heisenberg::renderer {
namespace {
const pl_tone_map_function displaySpline = [] {
    pl_tone_map_function fn{};
    fn.name = "heisenberg-display-spline";
    fn.description = "Display-referred Hermite spline";
    fn.scaling = PL_HDR_NITS;
    fn.map = [](float* values, const pl_tone_map_params* p) {
        color::mapDisplaySpline(values, p->lut_size, p->input_max, p->output_max);
    };
    return fn;
}();
} // namespace

pl_color_space normalizedVideo() {
    pl_color_space space{};
    space.primaries = PL_COLOR_PRIM_BT_2020;
    space.transfer = PL_COLOR_TRC_LINEAR;
    space.hdr.min_luma = PL_COLOR_HDR_BLACK;
    // Fixed signal envelope. Never use per-frame statistics for a composite.
    space.hdr.max_luma = color::ToneMapping::signalPeak;
    return space;
}

bool renderVideo(
    pl_renderer renderer,
    const pl_frame& source,
    const pl_frame& destination,
    PlaceboPass pass,
    const VideoOutput& output
) {
    auto params = placeboRenderParams(pass);
    auto map = pl_color_map_default_params;
    auto target = destination;
    using color::SurfaceEncoding;
    SurfaceEncoding encoding;
    switch (target.color.transfer) {
    case PL_COLOR_TRC_SRGB:
    case PL_COLOR_TRC_GAMMA24:
        encoding = SurfaceEncoding::Sdr;
        break;
    case PL_COLOR_TRC_PQ:
        encoding = SurfaceEncoding::Pq;
        break;
    case PL_COLOR_TRC_HLG:
        encoding = SurfaceEncoding::Hlg;
        break;
    case PL_COLOR_TRC_SCRGB:
        encoding = SurfaceEncoding::ScRgb;
        break;
    default:
        return false;
    }
    const auto tone = color::toneMapping(encoding, output);
    target.color.hdr.max_luma = tone.peak;
    target.color.hdr.min_luma = PL_COLOR_HDR_BLACK;
    map.tone_mapping_function = tone.bt2390 ? &pl_tone_map_bt2390 : &displaySpline;
    map.lut_size = 2048;
    map.contrast_recovery = 0;
    map.gamut_mapping = color::compressGamut(encoding) ? &pl_gamut_map_perceptual : &pl_gamut_map_clip;
    if (encoding == SurfaceEncoding::ScRgb) {
        target.color.hdr.prim = *pl_raw_primaries_get(PL_COLOR_PRIM_BT_2020);
    }
    params.color_map_params = &map;
    params.peak_detect_params = nullptr;
    auto dither = pl_dither_default_params;
    dither.temporal = false;
    params.dither_params = encoding == SurfaceEncoding::Sdr && output.dither ? &dither : nullptr;
    return pl_render_image(renderer, &source, &target, &params);
}
} // namespace heisenberg::renderer
