#include "OutputTransform.hpp"
#include "../Core/ColorConfiguration.hpp"

namespace heisenberg::renderer::color {
bool preservesPreviewCodes(const ColorOutputRequest& resolved) {
    return !resolved.video.enabled && resolved.colorSpace.empty() &&
           resolved.intent == ColorOutputIntent::CodePreserving && resolved.display == kExportDisplay &&
           resolved.view == kColorimetricView;
}

ColorOutputRequest videoOutput(const ColorSettings& settings, bool preview) {
    const auto& selection = preview ? settings.previewOutput : settings.exportOutput;
    ColorOutputRequest request{selection.display, selection.view};
    if (settings.managedVideo() && selection.view == kColorimetricView &&
        selection.display == (preview ? kPreviewDisplay : kExportDisplay)) {
        // OCIO owns the AP1 -> D65 transform. File/display adapters consume the
        // very same floating-point pixels, independently of the visible layers.
        request.colorSpace = kLinearVideo;
        request.video = {
            true, settings.video.mode == ProjectMode::Hdr, settings.video.curve == ToneCurve::Bt2390,
            float(settings.video.peakNits)
        };
    } else if (
        preview && settings.inputPolicyVersion == 2 && !settings.managedVideo() &&
        selection.display == kPreviewDisplay && selection.view == kColorimetricView
    ) {
        request.intent = ColorOutputIntent::CodePreserving;
    }
    return request;
}
} // namespace heisenberg::renderer::color
