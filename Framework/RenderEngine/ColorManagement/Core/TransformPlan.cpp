#include "TransformPlan.hpp"
#include "../Input/InputTransform.hpp"
#include "../Output/OutputTransform.hpp"
#include <stdexcept>

namespace heisenberg::renderer::color {
namespace {
using P = effects::ColorPrimaries;
using T = effects::ColorTransfer;
using S = SignalScale;
using O = TransformOwner;
constexpr Signal working{P::aces_ap1, T::linear, S::Nits100};
constexpr Signal normalized{P::bt2020, T::linear, S::Nits203};

Signal describe(const std::string& name) {
    if (name == kPreviewDisplay || name == "sRGB Encoded Rec.709 (sRGB)") {
        return {P::bt709, T::srgb, S::Code};
    }
    if (name == "Camera Rec.709") {
        return {P::bt709, T::bt709, S::Scene};
    }
    if (name == kExportDisplay) {
        return {P::bt709, T::gamma24, S::Code};
    }
    if (name == "Rec.1886 Rec.2020 - Display") {
        return {P::bt2020, T::gamma24, S::Code};
    }
    if (name == "Rec.2100-PQ - Display") {
        return {P::bt2020, T::pq, S::Code};
    }
    if (name == "Rec.2100-HLG - Display") {
        return {P::bt2020, T::hlg, S::Code};
    }
    if (name == kLinearVideo) {
        return {P::bt2020, T::linear, S::Nits100};
    }
    if (name == "Linear Rec.709 (sRGB)") {
        return {P::bt709, T::linear, S::Nits100};
    }
    if (name == "Linear P3-D65") {
        return {P::display_p3, T::linear, S::Nits100};
    }
    if (name == "sRGB Encoded P3-D65") {
        return {P::display_p3, T::srgb, S::Code};
    }
    if (name == "ACES2065-1") {
        return {P::aces_ap0, T::linear, S::Scene};
    }
    if (name == kWorkingSpace) {
        return working;
    }
    if (name == kGradingSpace) {
        return {P::aces_ap1, T::acescct, S::Scene};
    }
    if (name == "Gamma 2.2 Rec.709 - Display" || name == "Gamma 2.2 Encoded Rec.709") {
        return {P::bt709, T::gamma22, S::Code};
    }
    return {P::unknown, T::unknown, S::Code};
}
} // namespace

SourceTrace traceInput(
    const LayerInput& layer,
    std::shared_ptr<const FrameColor> native,
    std::string media,
    std::string clip,
    ColorRange range
) {
    SourceTrace trace{std::move(media), std::move(clip), std::move(native), layer.selection, layer.gain};
    auto rgb = describe(layer.selection.colorSpace);
    if (!layer.linearPrimaries.empty()) {
        rgb.primaries = describe(layer.linearPrimaries).primaries;
    }
    if (layer.scene) {
        rgb.scale = S::Scene;
    }
    auto packed = rgb;
    packed.range = range;
    trace.steps.push_back({Transform::Unpack, O::Libplacebo, packed, rgb});
    auto decoded = working;
    if (layer.scene) {
        decoded.scale = S::Scene;
    }
    if (layer.selection.colorSpace != kWorkingSpace) {
        trace.steps.push_back({Transform::Interpret, O::OpenColorIO, rgb, decoded});
    }
    if (layer.scene || layer.gain != 1.0) {
        trace.steps.push_back({Transform::Exposure, O::Berg, decoded, working});
    }
    return trace;
}

void SourceTrace::changeGradeDomain(const std::string& space) {
    const auto source = steps.empty() ? working : steps.back().output;
    const auto target = describe(space);
    if (target.primaries == P::unknown || target.transfer == T::unknown) {
        throw std::invalid_argument("Cannot describe grade domain: " + space);
    }
    if (source != target) {
        steps.push_back({Transform::ChangeGradeDomain, O::OpenColorIO, source, target});
    }
}

void SourceTrace::grade(const std::string& space) {
    changeGradeDomain(space);
    const auto domain = steps.empty() ? working : steps.back().output;
    steps.push_back({Transform::Grade, O::Berg, domain, domain});
}

Signal TransformPlan::result() const {
    return steps.empty() ? working : steps.back().output;
}

effects::GraphImageContract TransformPlan::contract() const {
    auto contract = effects::kWorkingImageContract;
    const auto signal = result();
    contract.primaries = signal.primaries;
    contract.transfer = signal.transfer;
    return contract;
}

void TransformPlan::composite() {
    if (!steps.empty()) {
        throw std::logic_error("Composite must precede the output transform");
    }
    steps.push_back({Transform::Composite, O::Berg, working, working});
}

void TransformPlan::prepareOutput(const ColorOutputRequest& output) {
    if (stage != ProcessingStage::Working || result() != working) {
        throw std::logic_error("Cannot apply output twice");
    }
    if (output.video.enabled) {
        if (output.colorSpace != kLinearVideo || output.view != kColorimetricView ||
            output.intent != ColorOutputIntent::Colorimetric) {
            throw std::invalid_argument("Video preparation requires the linear BT.2020 path");
        }
        stage = ProcessingStage::LinearVideo;
        auto linear = normalized;
        linear.scale = S::Nits100;
        steps.push_back({Transform::PrepareVideo, O::OpenColorIO, working, linear});
        steps.push_back({Transform::ScaleVideo, O::Berg, linear, normalized});
    } else {
        stage = ProcessingStage::OcioOutput;
        preservePreviewCodes = preservesPreviewCodes(output);
        const auto target = describe(output.colorSpace.empty() ? output.display : output.colorSpace);
        steps.push_back({Transform::DisplayView, O::OpenColorIO, working, target});
    }
}

std::vector<TransformStep> TransformPlan::adapt(SurfaceEncoding encoding, bool file) const {
    if (stage == ProcessingStage::Working || (file && encoding == SurfaceEncoding::ScRgb) ||
        (!file && encoding == SurfaceEncoding::Hlg)) {
        throw std::invalid_argument("Unsupported output handoff");
    }
    Signal target{P::bt709, file ? T::gamma24 : T::srgb, S::Code};
    if (encoding == SurfaceEncoding::ScRgb) {
        target = {P::bt709, T::scrgb, S::Nits80};
    }
    if (encoding == SurfaceEncoding::Pq) {
        target = {P::bt2020, T::pq, S::Code};
    }
    if (encoding == SurfaceEncoding::Hlg) {
        target = {P::bt2020, T::hlg, S::Code};
    }
    std::vector<TransformStep> branch;
    if (stage == ProcessingStage::LinearVideo) {
        if (result() != normalized) {
            throw std::invalid_argument("Invalid linear video signal");
        }
        branch.push_back({Transform::MapAndEncode, O::Libplacebo, normalized, target});
    } else {
        const auto source = result();
        if (encoding != SurfaceEncoding::Sdr || source.primaries != P::bt709 ||
            (source.transfer != T::gamma24 && source.transfer != T::srgb)) {
            throw std::invalid_argument("Selected OCIO output is incompatible with the delivery target");
        }
        if (!file && preservePreviewCodes) {
            // Historical unmanaged Rec.709 preview deliberately copies encoded
            // values into an sRGB surface without applying a transfer conversion.
            return {{Transform::PresentCodes, O::Libplacebo, source, target}};
        }
        if (source != target) {
            branch.push_back({Transform::AdaptDisplay, O::Libplacebo, source, target});
        }
    }
    auto sink = target;
    if (file) {
        sink.range = ColorRange::Limited;
    }
    branch.push_back({file ? Transform::QuantizeYuv : Transform::Present, O::Libplacebo, target, sink});
    return branch;
}
} // namespace heisenberg::renderer::color
