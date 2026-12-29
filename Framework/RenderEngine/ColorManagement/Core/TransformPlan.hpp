#pragma once

#include <Common/ImageContract.hpp>
#include <Common/VideoMetadata.hpp>
#include "../Input/InputResolver.hpp"
#include "../Mapping/ToneMapping.hpp"

namespace heisenberg::renderer::color {

// OCIO names disambiguate camera gamuts and encodings outside the image enums.
enum class SignalScale { Code, Scene, Nits100, Nits203, Nits80 };
enum class ProcessingStage { Working, LinearVideo, OcioOutput };
enum class TransformOwner { Libplacebo, OpenColorIO, Berg };
enum class Transform {
    Unpack,
    Interpret,
    Exposure,
    BlendSamples,
    ChangeGradeDomain,
    Grade,
    Composite,
    PrepareVideo,
    ScaleVideo,
    DisplayView,
    MapAndEncode,
    AdaptDisplay,
    Present,
    PresentCodes,
    QuantizeYuv
};

struct Signal {
    effects::ColorPrimaries primaries;
    effects::ColorTransfer transfer;
    SignalScale scale;
    ColorRange range = ColorRange::Full;
    bool operator==(const Signal&) const = default;
};

struct TransformStep {
    Transform transform;
    TransformOwner owner;
    Signal input;
    Signal output;
};

struct SourceTrace {
    std::string media;
    std::string clip;
    std::shared_ptr<const FrameColor> original;
    ColorInputResolve resolved;
    double gain = 1;
    std::vector<TransformStep> steps;
    void changeGradeDomain(const std::string& space);
    void grade(const std::string& space);
};

struct TransformPlan {
    ProcessingStage stage = ProcessingStage::Working;
    bool preservePreviewCodes = false;
    std::vector<SourceTrace> inputs;
    std::vector<TransformStep> steps;
    Signal result() const;
    effects::GraphImageContract contract() const;
    void composite();
    void prepareOutput(const ColorOutputRequest&);
    // Each sink adapts its own copy. The shared composite has no output HDR payload.
    std::vector<TransformStep> adapt(SurfaceEncoding, bool file) const;
};

struct LayerInput;
SourceTrace traceInput(
    const LayerInput&,
    std::shared_ptr<const FrameColor>,
    std::string media,
    std::string clip,
    ColorRange unpackRange
);
} // namespace heisenberg::renderer::color
