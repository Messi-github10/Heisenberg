#include "ColorSettings.hpp"

#include <exception>
#include <stdexcept>

namespace heisenberg {

namespace {

void setError(std::string* error, const std::string& value) {
    if (error) {
        *error = value;
    }
}

JsonValue outputJson(JsonValue value, const OutputSelection& output) {
    if (!value.is_object()) {
        value = JsonValue::object();
    }
    value["display"] = output.display;
    value["view"] = output.view;
    return value;
}

} // namespace

ColorSettings newProjectColorSettings() {
    ColorSettings settings;
    settings.semanticsVersion = 3;
    return settings;
}

ColorSettings legacyColorSettings() {
    ColorSettings settings;
    settings.inputPolicyVersion = 1;
    settings.semanticsVersion = 1;
    settings.previewOutput.view = "ACES 2.0 - SDR 100 nits (Rec.709)";
    settings.exportOutput.view = "ACES 2.0 - SDR 100 nits (Rec.709)";
    return settings;
}

bool supportedColorSettings(const ColorSettings& settings) {
    return settings.schemaVersion == 1 &&
           ((settings.inputPolicyVersion == 1 && settings.semanticsVersion == 1) ||
            (settings.inputPolicyVersion == 2 && settings.semanticsVersion == 2) || settings.managedVideo());
}

bool validateColorSettings(const ColorSettings& value, std::string* error) {
    if (value.schemaVersion <= 0 || value.inputPolicyVersion <= 0 || value.semanticsVersion <= 0 ||
        value.configId.empty() || value.previewOutput.display.empty() || value.previewOutput.view.empty() ||
        value.exportOutput.display.empty() || value.exportOutput.view.empty() ||
        !value.unknownFields.is_object()) {
        setError(error, "color settings versions and output selections must be valid");
        return false;
    }
    if (value.managedVideo()) {
        const auto& v = value.video;
        for (const auto& [id, o] : v.inputs) {
            if (id.empty() || o.primaries <= AVCOL_PRI_RESERVED0 || o.primaries == AVCOL_PRI_RESERVED ||
                o.primaries >= AVCOL_PRI_NB || o.transfer <= AVCOL_TRC_RESERVED0 ||
                o.transfer == AVCOL_TRC_RESERVED || o.transfer >= AVCOL_TRC_NB || int(o.matrix) < 0 ||
                o.matrix == AVCOL_SPC_RESERVED || o.matrix >= AVCOL_SPC_NB || int(o.range) < 0 ||
                o.range >= AVCOL_RANGE_NB || int(o.chroma) < 0 || o.chroma >= AVCHROMA_LOC_NB ||
                o.reference < InputReference::Auto || o.reference > InputReference::Scene ||
                !(o.exposureStops >= -16 && o.exposureStops <= 16)) {
                setError(error, "Invalid input color override");
                return false;
            }
        }
        if (!(v.referenceWhite >= 80 && v.referenceWhite <= v.peakNits && v.peakNits <= 10000 &&
              v.hlgPeak == 1000 && v.hlgGamma == 1.2)) {
            setError(
                error, "Expected 80 <= reference white <= peak <= 10000 nit and HLG 1000 nit / gamma 1.2"
            );
            return false;
        }
    }
    for (const auto& [ref, space] : value.inputColorSpaces) {
        if (ref.empty() || space.empty()) {
            setError(error, "input color overrides must have a mediaRef and color space");
            return false;
        }
    }
    return true;
}

JsonValue encodeColorSettings(const ColorSettings& value) {
    JsonValue result = value.unknownFields;
    if (value.managedVideo()) {
        const auto& v = value.video;
        auto& video = result["video"];
        for (const auto& [id, o] : v.inputs) {
            video["inputs"][id] = {
                {"primaries", int(o.primaries)},
                {"transfer", int(o.transfer)},
                {"matrix", int(o.matrix)},
                {"range", int(o.range)},
                {"chroma", int(o.chroma)},
                {"reference", o.reference == InputReference::Scene     ? "scene"
                              : o.reference == InputReference::Display ? "display"
                                                                       : "auto"},
                {"exposureStops", o.exposureStops}
            };
        }
        video["mode"] = v.mode == ProjectMode::Hdr ? "hdr" : "sdr";
        video["standard"] = v.standard == HdrStandard::Pq ? "pq" : "hlg";
        video["curve"] = v.curve == ToneCurve::Spline ? "spline" : "bt2390";
        video["referenceWhite"] = v.referenceWhite;
        video["peakNits"] = v.peakNits;
        video["hlgPeak"] = v.hlgPeak;
        video["hlgGamma"] = v.hlgGamma;
    }
    result["schemaVersion"] = value.schemaVersion;
    result["configId"] = value.configId;
    result["inputPolicyVersion"] = value.inputPolicyVersion;
    result["inputColorSpaces"] = value.inputColorSpaces;
    result["previewOutput"] =
        outputJson(result.value("previewOutput", JsonValue::object()), value.previewOutput);
    result["exportOutput"] =
        outputJson(result.value("exportOutput", JsonValue::object()), value.exportOutput);
    result["semanticsVersion"] = value.semanticsVersion;
    result["legacyDefaultsApplied"] = value.legacyDefaultsApplied;
    return result;
}

bool decodeColorSettings(const JsonValue& value, ColorSettings& result, std::string* error) {
    try {
        if (!value.is_object()) {
            setError(error, "color extension must be an object");
            return false;
        }
        const int policy = value.value("inputPolicyVersion", 1);
        const int semantics = value.value("semanticsVersion", 1);
        ColorSettings parsed = policy == 2 && semantics >= 2 ? ColorSettings{} : legacyColorSettings();
        parsed.schemaVersion = value.value("schemaVersion", 1);
        parsed.configId = value.value("configId", parsed.configId);
        parsed.inputPolicyVersion = policy;
        parsed.semanticsVersion = semantics;
        parsed.legacyDefaultsApplied = value.value("legacyDefaultsApplied", false);
        if (value.contains("inputColorSpaces")) {
            parsed.inputColorSpaces = value.at("inputColorSpaces").get<std::map<std::string, std::string>>();
        }
        const auto parseOutput = [&](const char* key, OutputSelection& output) {
            if (!value.contains(key)) {
                return;
            }
            const auto& item = value.at(key);
            if (!item.is_object()) {
                throw std::runtime_error("output selection must be an object");
            }
            output.display = item.value("display", output.display);
            output.view = item.value("view", output.view);
        };
        parseOutput("previewOutput", parsed.previewOutput);
        parseOutput("exportOutput", parsed.exportOutput);
        parsed.unknownFields = value;
        if (parsed.managedVideo()) {
            auto& video = parsed.unknownFields.at("video");
            auto& v = parsed.video;
            if (video.contains("inputs")) {
                if (!video.at("inputs").is_object()) {
                    throw std::runtime_error("Invalid input overrides");
                }
                for (const auto& [id, item] : video.at("inputs").items()) {
                    auto& o = v.inputs[id];
                    o.primaries = static_cast<AVColorPrimaries>(item.value("primaries", int(o.primaries)));
                    o.transfer =
                        static_cast<AVColorTransferCharacteristic>(item.value("transfer", int(o.transfer)));
                    o.matrix = static_cast<AVColorSpace>(item.value("matrix", int(o.matrix)));
                    o.range = static_cast<AVColorRange>(item.value("range", int(o.range)));
                    o.chroma = static_cast<AVChromaLocation>(item.value("chroma", int(o.chroma)));
                    const auto reference = item.value("reference", std::string("auto"));
                    if (reference == "scene") {
                        o.reference = InputReference::Scene;
                    } else if (reference == "display") {
                        o.reference = InputReference::Display;
                    } else if (reference != "auto") {
                        throw std::runtime_error("Invalid input reference");
                    }
                    o.exposureStops = item.value("exposureStops", 0.0);
                }
                video.erase("inputs");
            }
            auto mode = video.at("mode").get<std::string>();
            auto standard = video.at("standard").get<std::string>();
            auto curve = video.at("curve").get<std::string>();
            if ((mode != "sdr" && mode != "hdr") || (standard != "pq" && standard != "hlg") ||
                (curve != "spline" && curve != "bt2390")) {
                throw std::runtime_error("Unknown video color mode, standard or tone curve");
            }
            v.mode = mode == "hdr" ? ProjectMode::Hdr : ProjectMode::Sdr;
            v.standard = standard == "pq" ? HdrStandard::Pq : HdrStandard::Hlg;
            v.curve = curve == "spline" ? ToneCurve::Spline : ToneCurve::Bt2390;
            v.referenceWhite = video.at("referenceWhite").get<double>();
            v.peakNits = video.at("peakNits").get<double>();
            v.hlgPeak = video.at("hlgPeak").get<double>();
            v.hlgGamma = video.at("hlgGamma").get<double>();
            for (auto key :
                 {"mode", "standard", "curve", "referenceWhite", "peakNits", "hlgPeak", "hlgGamma"}) {
                video.erase(key);
            }
            if (video.empty()) {
                parsed.unknownFields.erase("video");
            }
        }
        for (const char* key :
             {"schemaVersion", "configId", "inputPolicyVersion", "inputColorSpaces", "semanticsVersion",
              "legacyDefaultsApplied"}) {
            parsed.unknownFields.erase(key);
        }
        for (const char* key : {"previewOutput", "exportOutput"}) {
            if (!parsed.unknownFields.contains(key)) {
                continue;
            }
            parsed.unknownFields[key].erase("display");
            parsed.unknownFields[key].erase("view");
            if (parsed.unknownFields[key].empty()) {
                parsed.unknownFields.erase(key);
            }
        }
        if (!validateColorSettings(parsed, error)) {
            return false;
        }
        result = std::move(parsed);
        return true;
    } catch (const std::exception& exception) {
        setError(error, std::string("invalid color settings: ") + exception.what());
        return false;
    }
}

} // namespace heisenberg
