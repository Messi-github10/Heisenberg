#include "ColorPipeline.hpp"
#include "../Input/InputTransform.hpp"
#include "../Output/OutputTransform.hpp"

namespace heisenberg::renderer::color {
ColorProcessor ColorTransformPipeline::inputProcessor(const LayerInput& input) const {
    const auto& source = input.selection.colorSpace;
    if (source == kWorkingSpace && input.gain == 1.0) {
        return {};
    }
    return processor(source, kWorkingSpace, input.gain, input.linearPrimaries);
}

ColorProcessor ColorTransformPipeline::outputProcessor(
    const ColorOutputRequest& request,
    bool finishedRec709,
    ColorOutputRequest& resolved,
    TransformPlan& plan
) const {
    resolved = {};
    if (request.video.enabled) {
        resolved = request;
        plan.prepareOutput(resolved);
        return processor(kWorkingSpace, kLinearVideo, kWorkingToNorm);
    }
    if (request.colorSpace.empty()) {
        resolved.display = request.display.empty() ? kPreviewDisplay : request.display;
        resolved.view = request.view.empty() ? kOutputView : request.view;
        if (request.intent == ColorOutputIntent::CodePreserving && finishedRec709 &&
            resolved.display == kPreviewDisplay && resolved.view == kColorimetricView) {
            resolved.display = kExportDisplay;
            resolved.intent = ColorOutputIntent::CodePreserving;
        }
    } else {
        resolved.colorSpace = request.colorSpace;
    }
    plan.prepareOutput(resolved);
    return resolved.colorSpace.empty() ? displayProcessor(kWorkingSpace, resolved.display, resolved.view)
                                       : processor(kWorkingSpace, resolved.colorSpace);
}
} // namespace heisenberg::renderer::color
