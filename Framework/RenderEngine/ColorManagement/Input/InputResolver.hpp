#pragma once
#include "../Core/ColorTypes.hpp"
#include <utility>

namespace heisenberg::renderer::color {
enum class InputSelectionSource { Override, Metadata, Fallback };
enum class FieldOrigin { Missing, Stream, Frame, Override };

struct ColorFieldOrigins {
    FieldOrigin primaries{}, transfer{}, matrix{}, range{}, chroma{};
};
enum class InputIssue {
    MissingPrimaries,
    MissingRange,
    MissingMatrix,
    MissingChroma,
    FallbackSpace,
    ConflictingTags,
    BaseLayerOnly
};

struct InputWarning {
    InputIssue reason;
    std::string message;
};

struct ColorInputResolve {
    VideoSpec observedMetadata;
    std::string overrideSpace;
    std::string colorSpace;
    InputSelectionSource source = InputSelectionSource::Fallback;
    ColorFieldOrigins origins;
    std::vector<std::string> diagnostics;
    std::vector<InputWarning> warnings;

    void warn(InputIssue reason, std::string message) {
        diagnostics.push_back(message);
        warnings.push_back({reason, std::move(message)});
    }
};
} // namespace heisenberg::renderer::color
