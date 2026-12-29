#include "../Core/ColorConfiguration.hpp"
extern "C" {
#include <libavutil/pixdesc.h>
}
#include <stdexcept>

namespace heisenberg::renderer::color {
ColorInputResolve ColorConfiguration::resolveInput(
    const VideoSpec& metadata,
    const std::string& overrideSpace,
    int inputPolicyVersion
) const {
    if (inputPolicyVersion != 1 && inputPolicyVersion != 2) {
        throw std::invalid_argument(
            "Unsupported input color policy version: " + std::to_string(inputPolicyVersion)
        );
    }

    const bool displayReferred = inputPolicyVersion == 2;
    ColorInputResolve result;
    result.observedMetadata = metadata;
    result.overrideSpace = overrideSpace;

    if (!overrideSpace.empty()) {
        result.colorSpace = canonicalSpace(overrideSpace);
        result.source = InputSelectionSource::Override;
        return result;
    }

    const auto primary = metadata.colorPrimaries;
    const auto transfer = metadata.colorTransfer;

    if (transfer == AVCOL_TRC_SMPTE2084 || transfer == AVCOL_TRC_ARIB_STD_B67) {
        if (primary != AVCOL_PRI_BT2020) {
            result.warn(
                InputIssue::MissingPrimaries, "PQ/HLG primaries absent or inconsistent; assuming BT.2020"
            );
        }
        result.colorSpace =
            transfer == AVCOL_TRC_SMPTE2084 ? "Rec.2100-PQ - Display" : "Rec.2100-HLG - Display";
    } else if (primary == AVCOL_PRI_BT709) {
        if (transfer == AVCOL_TRC_IEC61966_2_1) {
            result.colorSpace = displayReferred ? "sRGB - Display" : "sRGB Encoded Rec.709 (sRGB)";
        } else if (transfer == AVCOL_TRC_BT709 || transfer == AVCOL_TRC_SMPTE170M) {
            result.colorSpace = displayReferred ? "Rec.1886 Rec.709 - Display" : "Camera Rec.709";
        } else if (transfer == AVCOL_TRC_LINEAR) {
            result.colorSpace = "Linear Rec.709 (sRGB)";
        } else if (transfer == AVCOL_TRC_GAMMA22) {
            result.colorSpace = displayReferred ? "Gamma 2.2 Rec.709 - Display" : "Gamma 2.2 Encoded Rec.709";
        }
    } else if (primary == AVCOL_PRI_BT2020) {
        if (transfer == AVCOL_TRC_LINEAR) {
            result.colorSpace = "Linear Rec.2020";
        } else if (
            transfer == AVCOL_TRC_BT709 || transfer == AVCOL_TRC_BT2020_10 || transfer == AVCOL_TRC_BT2020_12
        ) {
            result.colorSpace = "Rec.1886 Rec.2020 - Display";
        }
    } else if (primary == AVCOL_PRI_SMPTE432) {
        if (transfer == AVCOL_TRC_LINEAR) {
            result.colorSpace = "Linear P3-D65";
        } else if (transfer == AVCOL_TRC_IEC61966_2_1) {
            result.colorSpace = "sRGB Encoded P3-D65";
        }
    }

    if (!result.colorSpace.empty()) {
        result.source = InputSelectionSource::Metadata;
    } else {
        const auto* desc = av_pix_fmt_desc_get(metadata.format);
        const bool rgb = desc && (desc->flags & AV_PIX_FMT_FLAG_RGB);
        result.colorSpace = displayReferred ? (rgb ? "sRGB - Display" : "Rec.1886 Rec.709 - Display")
                                            : (rgb ? "sRGB Encoded Rec.709 (sRGB)" : "Camera Rec.709");
        result.source = InputSelectionSource::Fallback;
        result.warn(
            InputIssue::FallbackSpace, "Unsupported or absent source primaries/transfer (" +
                                           std::to_string(int(primary)) + "," +
                                           std::to_string(int(transfer)) + "); explicit deterministic " +
                                           (rgb ? "RGB sRGB" : "video Rec.709") +
                                           " fallback; supply an input override for camera/log media"
        );
    }

    if (metadata.colorRange == AVCOL_RANGE_UNSPECIFIED) {
        result.warn(
            InputIssue::MissingRange,
            "Source range unspecified; input adapter must report its range fallback independently"
        );
    }

    return result;
}

} // namespace heisenberg::renderer::color
