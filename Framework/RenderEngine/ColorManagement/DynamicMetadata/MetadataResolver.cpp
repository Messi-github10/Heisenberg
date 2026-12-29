#include "MetadataResolver.hpp"
#include <stdexcept>

namespace heisenberg::renderer::color {
void checkBaseLayer(const VideoFrame& frame, ColorInputResolve& selection, bool traceFields) {
    const auto* metadata = frame.sourceColor();
    const auto& raw = metadata ? metadata->original : frame.spec();
    const VideoSpec empty;
    const auto& stream = metadata ? metadata->defaults.spec : empty;
    const auto& merged = frame.spec();
    auto trace = [&](FieldOrigin& origin, const char* name, auto value, auto fallback, auto effective,
                     auto unknown) {
        // Decode discarded reserved/out-of-range values but kept the raw tags in the trace.
        const bool valid = value != unknown && value == effective;
        if (origin != FieldOrigin::Override) {
            origin = valid                  ? FieldOrigin::Frame
                     : effective != unknown ? FieldOrigin::Stream
                                            : FieldOrigin::Missing;
        }
        if (!traceFields) {
            return;
        }
        if (!valid && value != unknown) {
            selection.warn(
                InputIssue::ConflictingTags,
                std::string(name) + " invalid frame tag " + std::to_string(int(value)) +
                    (effective == unknown ? ", no valid stream value" : ", using stream default")
            );
        } else if (value == unknown) {
            selection.diagnostics.push_back(
                std::string(name) + (effective == unknown ? " missing" : " from stream")
            );
        } else if (fallback != unknown && value != fallback) {
            selection.warn(
                InputIssue::ConflictingTags,
                std::string(name) + (origin == FieldOrigin::Override
                                         ? " conflict: explicit override supersedes frame and stream"
                                         : " conflict: frame overrides stream")
            );
        }
    };
    auto& fields = selection.origins;
    trace(
        fields.primaries, "primaries", raw.colorPrimaries, stream.colorPrimaries, merged.colorPrimaries,
        AVCOL_PRI_UNSPECIFIED
    );
    trace(
        fields.transfer, "transfer", raw.colorTransfer, stream.colorTransfer, merged.colorTransfer,
        AVCOL_TRC_UNSPECIFIED
    );
    trace(
        fields.matrix, "matrix", raw.colorSpace, stream.colorSpace, merged.colorSpace, AVCOL_SPC_UNSPECIFIED
    );
    trace(
        fields.range, "range", raw.colorRange, stream.colorRange, merged.colorRange, AVCOL_RANGE_UNSPECIFIED
    );
    trace(
        fields.chroma, "chroma", raw.chromaLocation, stream.chromaLocation, merged.chromaLocation,
        AVCHROMA_LOC_UNSPECIFIED
    );
    if (!metadata) {
        return;
    }
    bool dolby = metadata->defaults.dolbyVision, plus = metadata->defaults.hdr10Plus, vivid = false;
    for (auto& payload : metadata->dynamic) {
        if (payload.format == DynamicFormat::Hdr10Plus) {
            plus = true;
        } else if (payload.format == DynamicFormat::Vivid) {
            vivid = true;
        } else {
            dolby = true;
        }
    }
    if (!dolby && !plus && !vivid) {
        return;
    }
    auto trc = selection.observedMetadata.colorTransfer;
    if (selection.source == InputSelectionSource::Override) {
        if (selection.colorSpace == "Rec.2100-PQ - Display") {
            trc = AVCOL_TRC_SMPTE2084;
        } else if (selection.colorSpace == "Rec.2100-HLG - Display") {
            trc = AVCOL_TRC_ARIB_STD_B67;
        } else if (selection.colorSpace == kExportDisplay) {
            trc = AVCOL_TRC_BT709;
        } else {
            throw std::runtime_error(
                "Input space is incompatible with dynamic HDR base layer: " + selection.colorSpace
            );
        }
    }
    if (selection.source == InputSelectionSource::Fallback) {
        throw std::runtime_error("Cannot confirm dynamic HDR base transfer from fallback tags");
    }
    if (dolby) {
        const int id = metadata->defaults.baseCompatibility;
        if (!((id == 1 && trc == AVCOL_TRC_SMPTE2084) || (id == 4 && trc == AVCOL_TRC_ARIB_STD_B67) ||
              (id == 2 && trc == AVCOL_TRC_BT709))) {
            throw std::runtime_error("Dolby Vision requires a confirmed independently decodable base layer");
        }
        selection.warn(InputIssue::BaseLayerOnly, "Dolby Vision: using compatible base layer only");
    }
    if (plus || vivid) {
        if (trc != AVCOL_TRC_SMPTE2084 && !(vivid && !plus && trc == AVCOL_TRC_ARIB_STD_B67)) {
            throw std::runtime_error("Unrecognized dynamic HDR base transfer");
        }
        selection.warn(InputIssue::BaseLayerOnly, "Dynamic HDR mapping hints ignored; using base layer");
    }
}
} // namespace heisenberg::renderer::color
