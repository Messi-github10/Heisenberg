#pragma once

#include "Clip.hpp"
#include <Common/VideoSpec.hpp>

#include <map>

namespace heisenberg {

struct OutputSelection {
    std::string display = "sRGB - Display";
    std::string view = "Un-tone-mapped";
    bool operator==(const OutputSelection&) const = default;
};

enum class ProjectMode { Sdr, Hdr };
enum class HdrStandard { Pq, Hlg };
enum class ToneCurve { Spline, Bt2390 };
enum class InputReference { Auto, Display, Scene };

struct InputColorOverride {
    AVColorPrimaries primaries = AVCOL_PRI_UNSPECIFIED;
    AVColorTransferCharacteristic transfer = AVCOL_TRC_UNSPECIFIED;
    AVColorSpace matrix = AVCOL_SPC_UNSPECIFIED;
    AVColorRange range = AVCOL_RANGE_UNSPECIFIED;
    AVChromaLocation chroma = AVCHROMA_LOC_UNSPECIFIED;
    InputReference reference = InputReference::Auto;
    double exposureStops = 0;
    bool operator==(const InputColorOverride&) const = default;
};

struct VideoColorSettings {
    std::map<std::string, InputColorOverride> inputs;
    ProjectMode mode = ProjectMode::Sdr;
    HdrStandard standard = HdrStandard::Pq;
    ToneCurve curve = ToneCurve::Spline;
    double referenceWhite = 203;
    double peakNits = 1000;
    double hlgPeak = 1000;
    double hlgGamma = 1.2;
    bool operator==(const VideoColorSettings&) const = default;
};

struct ColorSettings {
    int schemaVersion = 1;
    std::string configId = "studio-config-v4.0.0_aces-v2.0_ocio-v2.5";
    int inputPolicyVersion = 2;
    std::map<std::string, std::string> inputColorSpaces;
    OutputSelection previewOutput;
    OutputSelection exportOutput{"Rec.1886 Rec.709 - Display", "Un-tone-mapped"};
    int semanticsVersion = 2;
    VideoColorSettings video;

    bool managedVideo() const {
        return semanticsVersion == 3 && inputPolicyVersion == 2;
    }

    bool legacyDefaultsApplied = false;
    JsonValue unknownFields = JsonValue::object();
    bool operator==(const ColorSettings&) const = default;
};

ColorSettings newProjectColorSettings();
ColorSettings legacyColorSettings();
bool supportedColorSettings(const ColorSettings& settings);
bool validateColorSettings(const ColorSettings& settings, std::string* error = nullptr);
JsonValue encodeColorSettings(const ColorSettings& settings);
bool decodeColorSettings(const JsonValue& value, ColorSettings& settings, std::string* error = nullptr);

} // namespace heisenberg
