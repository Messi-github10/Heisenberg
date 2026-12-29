#pragma once

#include <Common/Rational.hpp>
#include <Common/VideoDelivery.hpp>

#include <map>
#include <optional>
#include <vector>

namespace heisenberg {

enum class ExportVideoCodec { H264, H265 };
enum class EncoderBackend { Software, Auto, NVENC, AMF, QSV };

struct ExportRange {
    int64_t begin = 0;
    std::optional<int64_t> end; // exclusive, defaults to project end
};

struct ExportAudioStream {
    std::string id = "main";
    std::string bus = "main"; // main mix or "track:<composition track id>"
    std::string language = "und";
    std::string title;
    bool isDefault = true;
    int sampleRate = 48000;
    int bitRate = 192000;
};

struct ExportSubtitleCue {
    int64_t begin = 0, end = 0; // project frames
    std::string text;
};

struct ExportSubtitleStream {
    std::string id, language = "und", title;
    std::vector<ExportSubtitleCue> cues;
};

struct ExportTarget {
    std::string outputPath;
    bool overwrite = false;
    std::string container; // empty selects by final extension
    bool video = true;
    std::vector<ExportAudioStream> audio{{}};
    ExportVideoCodec videoCodec = ExportVideoCodec::H264;
    std::string preset = "medium"; // encoder speed
    std::optional<int> crf;
    int bitRate = 0;
    int maxBitRate = 0;
    int gop = 0;
    int bFrames = 3;
    int threads = 0;
    bool twoPass = false;
    EncoderBackend backend = EncoderBackend::Software;
    std::optional<uint64_t> adapterLuid; // hard constraint when supplied
    bool allowSoftwareFallback = false;
    std::string exportPreset = "project";
    unsigned presetVersion = 1;
    std::optional<int> width, height;
    bool inheritProjectSize = false;
    int bitDepth = 8;
    VideoDelivery delivery;
    bool preserveAlpha = false;
    std::optional<Rational> frameRate;
    std::map<std::string, std::string> metadata;
    std::vector<ExportSubtitleStream> subtitles;
    std::vector<uint8_t> coverJpeg;
};

struct ExportConfiguration {
    ExportRange range;
    std::vector<ExportTarget> targets;
    bool hardwareDecode = false;
    bool allowDecodeFallback = true;
    bool parallelDecode = true;
    size_t maxFramesInFlight = 2;
    uint64_t queueBytes = 512ull << 20;
    uint64_t gpuFrameBytes = 256ull << 20; // retained output images, excluding renderer internals
};

} // namespace heisenberg
