#pragma once

#include <Models/TimelineSettings.hpp>
#include <Export/ExportTypes.hpp>
#include <Export/Consumer/IExportSource.hpp>
#include <Media/Encoder/AudioEncoder.hpp>
#include <Media/Process/AudioResampler.hpp>
#include <Media/Encoder/VideoEncoder.hpp>
#include <Media/Muxer/Muxer.hpp>

namespace heisenberg {
struct Conversion {
    int width, height;
    bool nv12;
    VideoStandard standard;
    auto operator<=>(const Conversion&) const = default;
};

class AvformatConsumer {
  public:
    AvformatConsumer(
        ResolvedExportTarget&,
        const TimelineSettings&,
        ExportTargetProgress&,
        ExportResult&,
        int pass,
        const std::string& statsPath
    );
    void open(void* stagingHandle);
    int64_t nextFrame() const;
    Conversion conversion() const;

    bool usesGpuInput() const {
        return video_ && video_->usesGpuInput();
    }

    std::shared_ptr<AVFrame> prepareGpu(const renderer::RenderedFrame& frame) {
        return video_->prepareGpu(frame);
    }

    int64_t reserve(int64_t frame);
    void video(const AVFrame&, int64_t end);
    void audio(const std::string& bus, const AudioFrame&);
    void subtitles(int64_t frame);
    void endInput();
    void drain();
    void finish();

  private:
    struct Sound {
        std::string bus;
        int index = -1;
        AudioEncoder encoder;
        AudioResampler resampler;
        ExportStreamProgress& stats;
        int64_t start;
        Sound(const ExportAudioStream&, const ExportTimeline&, ExportStreamProgress&);
    };

    void append(Sound&, const AudioFrame&);
    void write(EncodedPackets, int stream, ExportStreamProgress&);
    ResolvedExportTarget& target_;
    ExportTargetProgress& progress_;
    ExportResult& result_;
    Muxer muxer_;
    std::unique_ptr<VideoEncoder> video_;
    bool analysis_ = false;
    int coverIndex_ = -1;
    int videoIndex_ = -1;
    int64_t requested_ = 0;
    std::vector<std::unique_ptr<Sound>> audio_;

    struct Subtitle {
        int index;
        size_t next = 0;
    };

    AVRational projectTimeBase_;
    std::vector<Subtitle> subtitles_;
};
} // namespace heisenberg
