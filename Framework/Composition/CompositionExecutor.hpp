#pragma once

#include <Common/AudioFrame.hpp>
#include <Common/VideoFrame.hpp>
#include <Composition/CompositionPlan.hpp>
#include <Media/MediaSource/MediaSourceTypes.hpp>

#include <functional>
#include <memory>
#include <utility>

namespace heisenberg {

struct TemporalPicture {
    size_t input = 0;
    int64_t offset = 0;
    bool warmup = false;
    std::shared_ptr<const VideoFrame> frame;
};

struct CompositionVideoLayer {
    std::shared_ptr<VideoFrame> frame;
    std::string trackId;
    std::string clipId;
    int64_t clipLocalFrame = 0;
    double opacity = 1.0;
    bool approximate = false;
    double sourceErrorSeconds = 0;
    std::vector<TemporalPicture> temporal;
    media_source::MediaTime requested, begin, end;
    std::shared_ptr<const VideoFrame> nextFrame;
    double nextWeight = 0;
};

struct CompositionVideoSample {
    // Visible decoded layers in canonical top-first track order.
    std::vector<CompositionVideoLayer> layers;
    // Source-mode convenience only. Timeline pictures are carried by layers.
    std::shared_ptr<VideoFrame> source;
    TimelineSettings settings;
    int64_t targetPosition = 0;
    Rational targetTimeBase{1, 1};
    uint64_t generation = 0;
    bool sourceMode = false;
    bool blank = false;
    bool degraded = false;
    bool approximate = false;
    double maxSourceErrorSeconds = 0;
    std::string clipId;
    std::string mediaRef;
    int64_t clipLocalFrame = 0;
    std::shared_ptr<const CompositionPlan> plan;
    // Wall time in the owner thread. Dispatch includes session admission,
    // worker queueing and decode. Queue/source are maxima across slots.
    uint64_t dispatchNs = 0, queueNs = 0, sourceNs = 0, assemblyNs = 0;
};

using CompositionStatus = media_source::Status;
enum class CompositionErrorPolicy { Strict, Preview };

template <class T> struct CompositionResult {
    CompositionStatus status = CompositionStatus::Succeeded;
    T value{};
    std::string error;
    bool degraded = false;

    explicit operator bool() const {
        return status == CompositionStatus::Succeeded;
    }
};

class CompositionExecutor {
  public:
    using Cancel = std::function<bool()>;
    using Context = media_source::Context;

    struct Options {
        bool hardwareDecode = false;
        CompositionErrorPolicy errorPolicy = CompositionErrorPolicy::Strict;
        bool allowFallback = true;
        bool sharedInput = false;
        size_t sessionLimit = 8;
        size_t historyFrames = 0;
        bool parallel = false;
        bool prefetch = false;
        bool skipNonReference = false;
    };

    struct Info {
        TimelineSettings settings;
        int64_t frameCount = 0;
        int64_t audioSampleCount = 0;
        double duration = 0.0;
        bool sourceMode = false;
        bool seekable = false;
        bool hasVideo = false;
        bool hasAudio = false;
    };

    using OpenResult = CompositionResult<Info>;
    using VideoResult = CompositionResult<CompositionVideoSample>;
    using AudioResult = CompositionResult<std::shared_ptr<AudioFrame>>;

    CompositionExecutor();
    ~CompositionExecutor();
    CompositionExecutor(const CompositionExecutor&) = delete;
    CompositionExecutor& operator=(const CompositionExecutor&) = delete;

    OpenResult open(const CompositionPlan& plan, Options options, Context context = {});
    OpenResult openSource(const std::string& path, Options options, Context context = {});
    VideoResult videoFrame(int64_t frame, Context context = {});
    AudioResult audioSamples(int64_t begin, int64_t end, Context context = {});
    void close();
    void reset();
    void setHardwareDecode(bool enabled);
    media_source::Statistics statistics() const;
    const Info& info() const;
    const CompositionPlan& plan() const;
    const std::vector<std::string>& warnings() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace heisenberg
