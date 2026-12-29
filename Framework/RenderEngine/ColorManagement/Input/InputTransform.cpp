#include "InputTransform.hpp"
#include <cmath>
#include "../DynamicMetadata/MetadataResolver.hpp"

namespace heisenberg::renderer::color {
LayerInput resolveLayer(
    const ColorConfiguration& config,
    const VideoFrame& source,
    const ColorSettings* settings,
    const std::string& media,
    ClipType type,
    std::string overrideSpace
) {
    LayerInput layer;
    layer.pixels = source.native();
    auto spec = source.spec();
    const bool managed = settings && settings->managedVideo();
    std::vector<std::string> diagnostics;
    ColorFieldOrigins origins;
    InputReference reference = InputReference::Auto;
    double exposure = 0;
    if (settings && overrideSpace.empty()) {
        auto it = settings->inputColorSpaces.find(media);
        if (it != settings->inputColorSpaces.end()) {
            overrideSpace = it->second;
        }
    }
    if (managed) {
        const auto& inputs = settings->video.inputs;
        if (auto it = inputs.find(media); it != inputs.end()) {
            // Only edit an independent AVFrame header. Its pixel storage stays shared.
            layer.pixels.reset(av_frame_clone(source.get()), [](AVFrame* f) { av_frame_free(&f); });
            if (!layer.pixels) {
                throw std::bad_alloc();
            }
            auto& f = *layer.pixels;
            const auto& o = it->second;
            reference = o.reference;
            exposure = o.exposureStops;
            auto set = [&](FieldOrigin& origin, auto value, auto missing, auto& field, auto& native,
                           const char* name) {
                if (value == missing) {
                    return;
                }
                native = field = value;
                origin = FieldOrigin::Override;
                diagnostics.push_back(std::string(name) + " override: " + std::to_string(int(value)));
            };
            set(origins.primaries, o.primaries, AVCOL_PRI_UNSPECIFIED, spec.colorPrimaries, f.color_primaries,
                "primaries");
            set(origins.transfer, o.transfer, AVCOL_TRC_UNSPECIFIED, spec.colorTransfer, f.color_trc,
                "transfer");
            set(origins.matrix, o.matrix, AVCOL_SPC_UNSPECIFIED, spec.colorSpace, f.colorspace, "matrix");
            set(origins.range, o.range, AVCOL_RANGE_UNSPECIFIED, spec.colorRange, f.color_range, "range");
            set(origins.chroma, o.chroma, AVCHROMA_LOC_UNSPECIFIED, spec.chromaLocation, f.chroma_location,
                "chroma");
        }
    }
    const bool splitHdr =
        managed && overrideSpace.empty() &&
        (spec.colorTransfer == AVCOL_TRC_SMPTE2084 || spec.colorTransfer == AVCOL_TRC_ARIB_STD_B67) &&
        (spec.colorPrimaries == AVCOL_PRI_BT709 || spec.colorPrimaries == AVCOL_PRI_SMPTE432);
    auto transferSpec = spec;
    if (splitHdr) {
        transferSpec.colorPrimaries = AVCOL_PRI_BT2020;
        layer.linearPrimaries =
            spec.colorPrimaries == AVCOL_PRI_BT709 ? "Linear Rec.709 (sRGB)" : "Linear P3-D65";
        diagnostics.emplace_back("Independent HDR input primaries: " + layer.linearPrimaries);
    }
    layer.selection =
        config.resolveInput(transferSpec, overrideSpace, settings ? settings->inputPolicyVersion : 2);
    layer.selection.observedMetadata = spec;
    auto& selection = layer.selection;
    selection.origins = origins;
    checkBaseLayer(source, selection, managed);
    selection.diagnostics.insert(selection.diagnostics.end(), diagnostics.begin(), diagnostics.end());
    const bool graphic = type == ClipType::Image || type == ClipType::Text || type == ClipType::Subtitle ||
                         type == ClipType::Lottie;
    const bool displayWhite = selection.colorSpace == kPreviewDisplay ||
                              selection.colorSpace == kExportDisplay ||
                              selection.colorSpace == "sRGB Encoded Rec.709 (sRGB)" ||
                              selection.colorSpace == "sRGB Encoded P3-D65" ||
                              selection.colorSpace == "Gamma 2.2 Encoded Rec.709" ||
                              selection.colorSpace == "Gamma 2.2 Rec.709 - Display" ||
                              selection.colorSpace == "Rec.1886 Rec.2020 - Display";
    if (managed) {
        // Only declared camera/scene spaces have scene-relative exposure.
        // Untagged linear video remains display-referred. Linear stills (EXR)
        // and explicit camera/scene OCIO inputs may select a display white.
        layer.scene = reference == InputReference::Scene ||
                      (reference == InputReference::Auto && (graphic || !overrideSpace.empty()) &&
                       config.sceneReferred(selection.colorSpace));
        if (layer.scene && (selection.colorSpace == "Rec.2100-PQ - Display" ||
                            selection.colorSpace == "Rec.2100-HLG - Display")) {
            throw std::runtime_error("A PQ or HLG display signal cannot be declared scene-linear");
        }
        layer.gain = std::exp2(exposure);
        if ((layer.scene || (graphic && displayWhite)) && settings->video.mode == ProjectMode::Hdr) {
            layer.gain *= settings->video.referenceWhite / 100;
        }
        if (layer.scene || exposure != 0) {
            selection.diagnostics.emplace_back(
                std::string(layer.scene ? "Scene" : "Display") + " input, RGB exposure gain " +
                std::to_string(layer.gain)
            );
        }
    }
    return layer;
}
} // namespace heisenberg::renderer::color
