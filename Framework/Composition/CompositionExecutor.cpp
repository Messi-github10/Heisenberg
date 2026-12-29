#include "CompositionExecutor.hpp"
#include <Media/Graphics/GraphicSource.hpp>

#include <Media/MediaSource/AudioStreamState.hpp>
#include <Media/Process/AudioResampler.hpp>

#include "Decode/DecodeScheduler.hpp"
#include "ExecutionPolicy/ExportExecutionPolicy.hpp"
#include "ExecutionPolicy/PreviewExecutionPolicy.hpp"

#include <Models/BlendMode.hpp>
#include <Models/ClipAppearance.hpp>

#include <algorithm>
#include <numeric>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace heisenberg {

namespace {
std::atomic_uint64_t nextRevision{1};
constexpr int64_t kMixBlock = 2048;
constexpr int64_t kMaxAudioRequest = 1024 * 1024;
using Context = CompositionExecutor::Context;
using Status = CompositionStatus;

bool cancelled(const Context& context) noexcept {
    return context.stopped();
}

media_source::MediaTime
sourceTime(const CompositionClip& clip, const CompositionSample& sample, Rational base) {
    const auto local =
        clip.visualSnapshot.reverse ? clip.durationFrames - 1 - sample.clipLocalFrame : sample.clipLocalFrame;
    const auto speed = Rational::fromDouble(clip.speed);
    const auto fraction = Rational::fromDouble(clip.visualSnapshot.trimStartFraction);
    if (speed.numerator() <= 0 || speed.denominator() <= 0 || fraction.denominator() <= 0 || local < 0) {
        return {-1, base};
    }
    const auto denominator = std::lcm(int64_t(speed.denominator()), int64_t(fraction.denominator()));
    if (denominator <= INT_MAX / base.denominator()) {
        const auto sub = int64_t(fraction.numerator()) * (denominator / fraction.denominator());
        const auto step = int64_t(speed.numerator()) * (denominator / speed.denominator());
        if (clip.trimStartFrame > (INT64_MAX - sub) / denominator) {
            return {-1, base};
        }
        const auto start = clip.trimStartFrame * denominator + sub;
        if (local > (INT64_MAX - start) / step) {
            return {-1, base};
        }
        return {start + local * step, Rational(base.numerator(), int(base.denominator() * denominator))};
    }
    if (sample.sourceSeconds >= static_cast<double>(INT64_MAX) / 1e9) {
        return {-1, base};
    }
    return {std::llround(sample.sourceSeconds * 1e9), Rational(1, 1000000000)};
}

float sampleAt(
    const media_source::AudioSamples& streams,
    const AudioSelection& selection,
    int channel,
    int64_t position
) {
    float value = 0;
    int offset = 0;
    for (const auto& slice : streams) {
        const auto& pcm = slice.pcm;
        const int first = offset;
        offset += slice.channels;
        if (!pcm || position < pcm->position() || position - pcm->position() >= pcm->samples()) {
            continue;
        }
        const auto sample = static_cast<int>(position - pcm->position());
        if (!selection.routes.empty()) {
            for (const auto& route : selection.routes) {
                if (route.output == channel && route.input >= first && route.input < offset) {
                    value += pcm->sampleRo(route.input - first, sample) * route.gain;
                }
            }
        } else {
            const int source = pcm->spec().channels == 1 ? 0 : channel;
            if (source < pcm->spec().channels) {
                value += pcm->sampleRo(source, sample);
            }
        }
    }
    return value;
}
} // namespace

struct CompositionExecutor::Impl {
    std::shared_ptr<const CompositionPlan> snapshot;
    std::unordered_map<std::string, PreparedClipAppearance> appearanceTracks;
    Options options;
    Info info;
    std::vector<std::string> warnings;
    DecodeScheduler scheduler;
    std::map<int, AudioResampler> channelMixers;
    std::unordered_set<std::string> reported;
    std::unordered_map<std::string, std::shared_ptr<VideoFrame>> graphicsCache;

    std::shared_ptr<VideoFrame> graphic(const CompositionClip& clip, uint64_t generation) {
        auto it = graphicsCache.find(clip.id);
        if (it == graphicsCache.end()) {
            const auto& source = clip.visualSnapshot;
            if (!isTitle(source.mediaType) &&
                (!clip.fileVersion || clip.fileVersion != media_source::localVersion(clip.sourcePath))) {
                throw std::runtime_error("Missing or changed still image");
            }
            auto pixels =
                isTitle(source.mediaType)
                    ? graphics::rasterizeTitle(source, info.settings.width(), info.settings.height())
                    : graphics::loadImage(clip.sourcePath);
            if (graphicsCache.size() >= 8) {
                graphicsCache.erase(graphicsCache.begin());
            }
            it = graphicsCache.emplace(clip.id, std::move(pixels)).first;
        }
        auto image = it->second->clone();
        if (!image) {
            throw std::bad_alloc();
        }
        image->bindSource(clip.sourceVersion ? clip.sourceVersion : snapshot->revision, generation);
        return image;
    }

    const IExecutionPolicy& policy() const {
        static const PreviewExecutionPolicy preview;
        static const ExportExecutionPolicy strict;
        if (options.errorPolicy == CompositionErrorPolicy::Preview) {
            return preview;
        }
        return strict;
    }

    void reset() {
        scheduler = {};
        channelMixers.clear();
        reported.clear();
        scheduler.pool.capacity = options.sessionLimit;
    }

    media_source::SourceConfig config(const CompositionClip& clip) const {
        media_source::SourceConfig result{clip.sourcePath,          clip.mediaRef,
                                          clip.sourceVersion,       info.settings.audioSpec(),
                                          options.hardwareDecode,   options.allowFallback,
                                          options.sharedInput,      options.historyFrames,
                                          clip.audioSelection,      options.prefetch,
                                          options.skipNonReference, clip.resolvedAudio};
        result.fileVersion = clip.fileVersion;
        if (!clip.audioSelectionError.empty()) {
            result.audioSelection = {AudioSelection::Mode::Disabled};
        }
        // Resolve hardware lazily when the first video sample is requested.
        return result;
    }

    Status
    failure(const std::string& key, const std::string& path, const std::string& message, std::string& error) {
        error = key + ": " + message;
        if (!policy().allowSubstitution()) {
            return Status::Failure;
        }
        const std::string warning = "unavailable media: " + path + " (" + error + ")";
        const auto stage = message.substr(0, message.find(" ("));
        if (reported.emplace(key + "\n" + path + "\n" + stage).second) {
            warnings.push_back(warning);
        }
        return Status::Succeeded;
    }

    const CompositionClip*
    clipAt(const std::vector<CompositionClip>& clips, int64_t sample, size_t& index) const {
        auto next =
            std::upper_bound(clips.begin(), clips.end(), sample, [&](int64_t p, const CompositionClip& clip) {
                return p < info.settings.audioSamplePosition(clip.startFrame);
            });
        if (next == clips.begin()) {
            return nullptr;
        }
        const auto found = std::prev(next);
        if (sample >= info.settings.audioSamplePosition(found->startFrame + found->durationFrames)) {
            return nullptr;
        }
        index = static_cast<size_t>(found - clips.begin());
        return &*found;
    }

    int64_t boundary(const std::vector<CompositionClip>& clips, int64_t begin, int64_t end) const {
        for (const auto& clip : clips) {
            const auto start = info.settings.audioSamplePosition(clip.startFrame);
            const auto stop = info.settings.audioSamplePosition(clip.startFrame + clip.durationFrames);
            if (start > begin) {
                end = std::min(end, start);
            }
            if (stop > begin) {
                end = std::min(end, stop);
            }
        }
        return end;
    }

    double sourcePosition(const CompositionClip& clip, int64_t target) const {
        const long double rate = info.settings.sampleRate();
        const long double timeBase = static_cast<long double>(info.settings.timeBase().numerator()) /
                                     info.settings.timeBase().denominator();
        const long double local =
            clip.visualSnapshot.reverse
                ? info.settings.audioSamplePosition(clip.startFrame + clip.durationFrames) - 1 -
                      static_cast<long double>(target)
                : static_cast<long double>(target) - info.settings.audioSamplePosition(clip.startFrame);
        return static_cast<double>(
            (clip.trimStartFrame + clip.visualSnapshot.trimStartFraction) * timeBase * rate +
            local * clip.speed
        );
    }

    Status mixContribution(
        const CompositionTrack& track,
        const CompositionClip& clip,
        int64_t begin,
        int64_t end,
        AudioFrame& output,
        int64_t outputBegin,
        const Context& context,
        std::string& error
    ) {
        if (track.muted || clip.audioSelection.mode == AudioSelection::Mode::Disabled) {
            return Status::Succeeded;
        }
        if (clip.sourcePath.empty() && options.errorPolicy == CompositionErrorPolicy::Preview) {
            error = "Offline audio on " + clip.id;
            return Status::Succeeded;
        }
        if (!clip.audioSelectionError.empty()) {
            return failure(clip.id, clip.sourcePath, clip.audioSelectionError, error);
        }
        const double firstPosition = sourcePosition(clip, clip.visualSnapshot.reverse ? end - 1 : begin);
        const double lastPosition = sourcePosition(clip, clip.visualSnapshot.reverse ? begin : end - 1);
        if (!std::isfinite(firstPosition) || !std::isfinite(lastPosition) ||
            firstPosition < static_cast<double>(std::numeric_limits<int64_t>::min()) ||
            lastPosition >= static_cast<double>(std::numeric_limits<int64_t>::max() - 2)) {
            error = "Audio source sample mapping overflow";
            return Status::Failure;
        }
        const auto first = static_cast<int64_t>(std::floor(firstPosition));
        const auto last = static_cast<int64_t>(std::floor(lastPosition)) + 1;
        auto lease = scheduler.pool.borrow(config(clip), context);
        if (lease.status == Status::Cancelled) {
            return Status::Cancelled;
        }
        if (!lease) {
            return failure(clip.id, clip.sourcePath, lease.error, error);
        }
        if (lease.value->info().audioStreams.empty()) {
            if (track.type == ClipType::Audio) {
                return failure(clip.id, clip.sourcePath, "Required audio stream unavailable", error);
            }
            return Status::Succeeded;
        }
        const int64_t interpolation = lastPosition > std::floor(lastPosition) ? 1 : 0;
        auto samples = lease.value->audioSamples(first, last + interpolation, context);
        if (samples.status == Status::End) {
            return Status::Succeeded;
        }
        if (samples.status == Status::Cancelled) {
            return Status::Cancelled;
        }
        if (!samples) {
            return failure(clip.id, clip.sourcePath, samples.error, error);
        }
        // Custom routes address the original ordered planes. For ordinary
        // playback, FFmpeg applies the layout-aware output matrix at 1:1 rate.
        if (clip.audioSelection.routes.empty()) {
            const auto outputSpec = info.settings.audioSpec();
            for (auto& slice : samples.value) {
                if (!slice.pcm) {
                    continue;
                }
                const auto& inputSpec = slice.pcm->spec();
                if (inputSpec.channels == outputSpec.channels && inputSpec.layout == outputSpec.layout &&
                    inputSpec.channelMask == outputSpec.channelMask) {
                    continue;
                }
                auto& mixer = channelMixers[slice.stream];
                auto converted = mixer.convert(*slice.pcm, outputSpec);
                if (!converted || mixer.failed() || converted->samples() != slice.pcm->samples()) {
                    return failure(
                        clip.id, clip.sourcePath, "Cannot route stream " + std::to_string(slice.stream), error
                    );
                }
                converted->setPosition(slice.pcm->position());
                slice.pcm = std::move(converted);
            }
        }
        // On an integer 1:1 mapping the neighbouring sample has zero weight.
        // Accumulate contiguous planes, leaving any missing tail untouched.
        if (!clip.visualSnapshot.reverse && clip.speed == 1.0 && !clip.fadeInFrames && !clip.fadeOutFrames &&
            clip.audioSelection.routes.empty() && samples.value.size() == 1 && first >= 0 &&
            last <= (int64_t{1} << 53) && firstPosition == first && lastPosition == last - 1 &&
            last - first == end - begin) {
            const auto& pcm = samples.value.front().pcm;
            if (pcm && pcm->position() == first && pcm->spec().channels == output.spec().channels) {
                const int count = std::min<int64_t>(pcm->samples(), end - begin);
                for (int offset = 0; offset < count;) {
                    if (cancelled(context)) {
                        return Status::Cancelled;
                    }
                    const int length = std::min(256, count - offset);
                    for (int ch = 0; ch < output.spec().channels; ++ch) {
                        const float* src = pcm->channelRo(ch) + offset;
                        float* dst = output.channelRw(ch) + (begin - outputBegin) + offset;
                        if (clip.volume == 1.0) {
                            for (int i = 0; i < length; ++i) {
                                dst[i] += src[i];
                            }
                        } else {
                            for (int i = 0; i < length; ++i) {
                                dst[i] += static_cast<float>(static_cast<double>(src[i]) * clip.volume);
                            }
                        }
                    }
                    offset += length;
                }
                return Status::Succeeded;
            }
        }
        const int rate = info.settings.sampleRate();
        const auto clipStart = info.settings.audioSamplePosition(clip.startFrame);
        const double duration = info.settings.secondsFromFrame(clip.durationFrames);
        const double fadeIn = info.settings.secondsFromFrame(clip.fadeInFrames);
        const double fadeOut = info.settings.secondsFromFrame(clip.fadeOutFrames);
        for (int64_t target = begin; target < end; ++target) {
            if ((target - begin) % 256 == 0 && cancelled(context)) {
                return Status::Cancelled;
            }
            const double time = static_cast<double>(target - clipStart) / rate;
            double gain = clip.volume;
            if (fadeIn > 0) {
                gain *= std::clamp(time / fadeIn, 0.0, 1.0);
            }
            if (fadeOut > 0) {
                gain *= std::clamp((duration - time) / fadeOut, 0.0, 1.0);
            }
            const double position = sourcePosition(clip, target);
            const auto lower = static_cast<int64_t>(std::floor(position));
            const double fraction = position - lower;
            for (int channel = 0; channel < info.settings.channels(); ++channel) {
                const double value =
                    sampleAt(samples.value, clip.audioSelection, channel, lower) * (1.0 - fraction) +
                    sampleAt(samples.value, clip.audioSelection, channel, lower + 1) * fraction;
                output.sampleRw(channel, static_cast<int>(target - outputBegin)) +=
                    static_cast<float>(value * gain);
            }
        }
        return Status::Succeeded;
    }
};

CompositionExecutor::CompositionExecutor() : impl_(std::make_unique<Impl>()) {}

CompositionExecutor::~CompositionExecutor() = default;

void CompositionExecutor::reset() {
    impl_->reset();
}

void CompositionExecutor::setHardwareDecode(bool enabled) {
    if (impl_->options.hardwareDecode == enabled) {
        return;
    }
    impl_->options.hardwareDecode = enabled;
    reset();
}

void CompositionExecutor::close() {
    impl_->reset();
    impl_->snapshot.reset();
    impl_->graphicsCache.clear();
    impl_->appearanceTracks.clear();
    impl_->info = {};
    impl_->warnings.clear();
}

media_source::Statistics CompositionExecutor::statistics() const {
    return impl_->scheduler.pool.statistics();
}

const CompositionExecutor::Info& CompositionExecutor::info() const {
    return impl_->info;
}

const CompositionPlan& CompositionExecutor::plan() const {
    static const CompositionPlan empty;
    return impl_->snapshot ? *impl_->snapshot : empty;
}

const std::vector<std::string>& CompositionExecutor::warnings() const {
    return impl_->warnings;
}

CompositionExecutor::OpenResult
CompositionExecutor::open(const CompositionPlan& plan, Options options, Context context) {
    auto snapshot = std::make_shared<CompositionPlan>(plan);
    auto retained = std::move(impl_->scheduler);
    close();
    if (cancelled(context)) {
        return {Status::Cancelled, {}, {}};
    }
    const auto& owned = *snapshot;
    std::string error;
    if (!owned.settings.valid(&error) || owned.frameCount < 0) {
        return {Status::Failure, {}, error.empty() ? "Negative composition duration" : error};
    }
    std::unordered_set<std::string> ids;
    std::unordered_map<std::string, PreparedClipAppearance> appearanceTracks;
    for (const auto& track : owned.tracks) {
        if (track.id.empty() || !ids.insert(track.id).second ||
            (track.type != ClipType::Video && track.type != ClipType::Audio)) {
            return {Status::Failure, {}, "Invalid composition track identity or type"};
        }
        int64_t previousEnd = 0;
        for (const auto& clip : track.clips) {
            if (track.type == ClipType::Video) {
                if (!parseBlendMode(clip.visualSnapshot.blendMode)) {
                    return {Status::Failure, {}, "Unsupported clip blend mode: " + clip.id};
                }
                if (!prepareClipAppearance(clip.visualSnapshot, appearanceTracks[clip.id], &error)) {
                    return {Status::Failure, {}, "Invalid clip appearance: " + clip.id + ": " + error};
                }
            }
            if (clip.id.empty() || !ids.insert(clip.id).second || clip.startFrame < previousEnd ||
                clip.durationFrames <= 0 || clip.trimStartFrame < 0 || clip.trimEndFrame < 0 ||
                !(clip.visualSnapshot.trimStartFraction >= 0 && clip.visualSnapshot.trimStartFraction < 1) ||
                !(clip.visualSnapshot.trimEndFraction >= 0 && clip.visualSnapshot.trimEndFraction < 1) ||
                !(clip.visualSnapshot.retimeRemainder >= 0 &&
                  clip.visualSnapshot.retimeRemainder < clip.speed) ||
                clip.startFrame > owned.frameCount ||
                clip.durationFrames > owned.frameCount - clip.startFrame || !std::isfinite(clip.speed) ||
                clip.speed <= 0 || !std::isfinite(clip.volume) ||
                !std::isfinite(clip.visualSnapshot.opacity) || clip.visualSnapshot.opacity < 0.0 ||
                clip.visualSnapshot.opacity > 1.0 || clip.fadeInFrames < 0 || clip.fadeOutFrames < 0) {
                return {
                    Status::Failure,
                    {},
                    "Invalid identity, timing or overlapping clips in composition track " + track.id
                };
            }
            previousEnd = clip.startFrame + clip.durationFrames;
        }
    }
    std::unordered_map<std::string, uint64_t> versions;
    for (auto& track : snapshot->tracks) {
        for (auto& clip : track.clips) {
            if (isGraphic(clip.visualSnapshot.mediaType)) {
                clip.audioSelection = {AudioSelection::Mode::Disabled};
            }
            if (clip.fileVersion || isTitle(clip.visualSnapshot.mediaType)) {
                continue;
            }
            auto [it, first] = versions.try_emplace(clip.sourcePath);
            if (first) {
                it->second = media_source::localVersion(clip.sourcePath);
            }
            clip.fileVersion = it->second;
            if (!clip.sourceVersion) {
                clip.sourceVersion = it->second;
            }
        }
    }
    snapshot->revision = nextRevision.fetch_add(1, std::memory_order_relaxed);
    impl_->snapshot = std::move(snapshot);
    impl_->appearanceTracks = std::move(appearanceTracks);
    impl_->scheduler = std::move(retained);
    impl_->options = options;
    impl_->scheduler.pool.capacity = options.sessionLimit;
    impl_->warnings = impl_->snapshot->warnings;
    impl_->info.settings = impl_->snapshot->settings;
    impl_->info.frameCount = impl_->snapshot->frameCount;
    impl_->info.audioSampleCount = impl_->info.settings.audioSamplePosition(impl_->info.frameCount);
    impl_->info.duration = impl_->info.settings.secondsFromFrame(impl_->info.frameCount);
    impl_->info.seekable = impl_->info.frameCount > 0;
    std::vector<media_source::SourceConfig> compatible;
    for (const auto& track : impl_->snapshot->tracks) {
        for (const auto& clip : track.clips) {
            if (!isGraphic(clip.visualSnapshot.mediaType)) {
                compatible.push_back(impl_->config(clip));
            }
        }
        impl_->info.hasVideo |= track.type == ClipType::Video && !track.clips.empty();
        impl_->info.hasAudio |=
            !track.muted && std::any_of(track.clips.begin(), track.clips.end(), [](const auto& clip) {
                return clip.audioSelection.mode != AudioSelection::Mode::Disabled &&
                       (!clip.resolvedAudio || !clip.resolvedAudio->empty());
            });
    }
    impl_->scheduler.pool.retain(compatible);
    return {Status::Succeeded, impl_->info, {}};
}

CompositionExecutor::OpenResult
CompositionExecutor::openSource(const std::string& path, Options options, Context context) {
    const std::string sourcePath = path;
    close();
    if (cancelled(context)) {
        return {Status::Cancelled, {}, {}};
    }
    auto settings = TimelineSettings::hd1080p24();
    CompositionClip clip;
    clip.id = "source-clip";
    clip.sourcePath = sourcePath;
    clip.sourceVersion = clip.fileVersion = media_source::localVersion(sourcePath);
    impl_->options = options;
    impl_->scheduler.pool.capacity = options.sessionLimit;
    impl_->info.settings = settings;
    if (graphics::isStillPath(sourcePath)) {
        try {
            auto image = graphics::loadImage(sourcePath);
            auto video = settings.videoSpec();
            video.width = image->spec().width;
            video.height = image->spec().height;
            CompositionPlan plan;
            plan.settings = TimelineSettings(video, settings.audioSpec());
            plan.frameCount = int64_t(std::llround(plan.settings.fps() * graphics::defaultSeconds));
            clip.durationFrames = clip.visualSnapshot.durationFrames = plan.frameCount;
            clip.visualSnapshot.mediaType = clip.visualSnapshot.sourceClipType = ClipType::Image;
            plan.tracks = {{"source-track", ClipType::Video, false, false, {clip}}};
            auto opened = open(plan, options, context);
            if (opened) {
                impl_->graphicsCache.emplace(clip.id, std::move(image));
                opened.value.sourceMode = impl_->info.sourceMode = true;
            }
            return opened;
        } catch (const std::exception& e) {
            return {Status::Failure, {}, e.what()};
        }
    }
    auto lease = impl_->scheduler.pool.borrow(impl_->config(clip), context);
    if (!lease) {
        return {lease.status, {}, lease.error};
    }
    const auto& source = lease.value->info();
    if (!source.duration) {
        return {Status::Failure, {}, "Source duration unknown"};
    }
    auto video = settings.videoSpec();
    if (source.videoStream >= 0) {
        video.width = source.width;
        video.height = source.height;
    }
    video.frameRate = source.rate;
    video.timeBase = source.rate.flipped();
    settings = TimelineSettings(video, settings.audioSpec());
    const double frames = std::ceil(*source.duration * settings.fps());
    const double samples = std::round(*source.duration * settings.sampleRate());
    if (!std::isfinite(frames) || frames <= 0 ||
        frames >= static_cast<double>(std::numeric_limits<int64_t>::max()) || !std::isfinite(samples) ||
        samples >= static_cast<double>(std::numeric_limits<int64_t>::max())) {
        return {Status::Failure, {}, "Media duration is empty or exceeds sample/frame range"};
    }

    CompositionPlan sourcePlan;
    sourcePlan.revision = nextRevision.fetch_add(1, std::memory_order_relaxed);
    sourcePlan.settings = settings;
    sourcePlan.frameCount = static_cast<int64_t>(frames);
    clip.durationFrames = sourcePlan.frameCount;
    sourcePlan.tracks = {{"source-track", ClipType::Video, false, false, {clip}}};
    impl_->snapshot = std::make_shared<const CompositionPlan>(std::move(sourcePlan));
    impl_->info.settings = settings;
    impl_->info.frameCount = static_cast<int64_t>(frames);
    impl_->info.audioSampleCount = static_cast<int64_t>(samples);
    impl_->info.duration = *source.duration;
    impl_->info.sourceMode = true;
    impl_->info.seekable = source.seekable;
    impl_->info.hasVideo = source.videoStream >= 0;
    impl_->info.hasAudio = !source.audioStreams.empty();
    return {Status::Succeeded, impl_->info, {}};
}

CompositionExecutor::VideoResult CompositionExecutor::videoFrame(int64_t frame, Context context) {
    if (cancelled(context)) {
        return {Status::Cancelled, {}, {}};
    }
    if (!impl_->snapshot) {
        return {Status::Failure, {}, "Composition is not open"};
    }
    if (frame < 0) {
        return {Status::Failure, {}, "Negative video frame"};
    }
    if (frame >= impl_->info.frameCount) {
        return {Status::End, {}, {}};
    }
    CompositionVideoSample output;
    output.settings = impl_->info.settings;
    output.targetPosition = frame;
    output.targetTimeBase = output.settings.timeBase();
    output.generation = context.generation;
    output.sourceMode = impl_->info.sourceMode;
    output.plan = impl_->snapshot;
    std::string error;
    auto samples = impl_->snapshot->videoSamplesAt(frame);
    DecodeBatch requests;

    struct Dependency {
        size_t slot;
        TemporalPicture picture;
    };

    struct LayerRead {
        size_t primary;
        std::vector<Dependency> dependencies;
        std::optional<size_t> next;
        double nextWeight = 0;
    };

    std::vector<LayerRead> layers;
    for (const auto& sample : samples) {
        if (sample.hidden) {
            continue;
        }
        const auto& clip = impl_->snapshot->tracks[sample.trackIndex].clips[sample.clipIndex];
        if (isGraphic(clip.visualSnapshot.mediaType)) {
            layers.emplace_back();
            continue;
        }
        auto config = impl_->config(clip);
        if (clip.visualSnapshot.blendFrames || clip.visualSnapshot.reverse) {
            config.skipNonReference = false;
        }
        const auto earliest = output.settings.secondsFromFrame(clip.trimStartFrame);
        const auto requestAt = [&](int64_t offset, double tolerance) {
            auto adjacent = sample;
            adjacent.clipLocalFrame += offset;
            adjacent.sourceSeconds +=
                output.settings.secondsFromFrame(clip.visualSnapshot.reverse ? -offset : offset) * clip.speed;
            const auto target = sourceTime(clip, adjacent, output.targetTimeBase);
            auto found = std::find_if(requests.begin(), requests.end(), [&](const auto& request) {
                return media_source::sameVideoInput(request.config, config) && !(target < request.time) &&
                       !(request.time < target);
            });
            const auto slot = static_cast<size_t>(found - requests.begin());
            if (found == requests.end()) {
                requests.push_back({config, target, tolerance, earliest});
            } else {
                found->tolerance = std::min(found->tolerance, tolerance);
                found->earliest = std::max(found->earliest, earliest);
            }
            return slot;
        };
        LayerRead layer{};
        if (clip.temporalInputs.empty()) {
            layer.primary = requestAt(
                0, (clip.visualSnapshot.blendFrames || clip.visualSnapshot.reverse)
                       ? 0
                       : impl_->policy().sourceTolerance(context.scrubTolerance, clip.speed)
            );
        } else {
            // Request the window in source order, merging coincident offsets
            // across ports and layers. Never read through a neighbouring cut.
            std::map<int64_t, std::vector<TemporalPicture>> window;
            window[0];
            config.skipNonReference = false;
            size_t count = 0;
            for (size_t input = 0; input < clip.temporalInputs.size(); ++input) {
                const auto& spec = clip.temporalInputs[input];
                if (spec.firstFrameOffset > spec.lastFrameOffset) {
                    return {Status::Failure, {}, "Inverted temporal window for " + clip.id};
                }
                const auto start = std::max<int64_t>(
                    -sample.clipLocalFrame, static_cast<int64_t>(spec.firstFrameOffset) - spec.warmupFrames
                );
                const auto stop =
                    std::min<int64_t>(clip.durationFrames - sample.clipLocalFrame - 1, spec.lastFrameOffset);
                for (int64_t offset = start; offset <= stop; ++offset) {
                    if (++count > 256) {
                        return {Status::Failure, {}, "Temporal input budget exceeded for " + clip.id};
                    }
                    window[offset].push_back({input, offset, offset < spec.firstFrameOffset});
                }
            }
            for (auto& [offset, ports] : window) {
                const auto slot = requestAt(offset, 0);
                if (!offset) {
                    layer.primary = slot;
                }
                for (auto& picture : ports) {
                    layer.dependencies.push_back({slot, std::move(picture)});
                }
            }
        }
        layers.push_back(std::move(layer));
    }
    const auto dispatch = std::chrono::steady_clock::now();
    impl_->scheduler.run(
        requests, context, impl_->options.parallel,
        impl_->options.errorPolicy == CompositionErrorPolicy::Preview
    );
    // Use the actual decoded presentation interval, including variable-rate
    // pictures. Independent neighbouring clips are never interpolation inputs.
    DecodeBatch adjacent;
    size_t layerIndex = 0;
    for (const auto& sample : samples) {
        if (sample.hidden) {
            continue;
        }
        auto& read = layers[layerIndex++];
        const auto& clip = impl_->snapshot->tracks[sample.trackIndex].clips[sample.clipIndex];
        if (!clip.visualSnapshot.blendFrames || isGraphic(clip.visualSnapshot.mediaType)) {
            continue;
        }
        const auto& request = requests[read.primary];
        const auto& picture = request.result.value;
        if (!request.result || !picture.covers(request.time) || !(picture.begin < request.time)) {
            continue;
        }
        const double limit = output.settings.secondsFromFrame(clip.trimStartFrame) +
                             clip.visualSnapshot.trimStartFraction * output.settings.timeBase().toDouble() +
                             output.settings.secondsFromFrame(clip.durationFrames) * clip.speed;
        if (picture.end.seconds() >= limit - 1e-10) {
            continue;
        }
        const auto fraction = (request.time.seconds() - picture.begin.seconds()) /
                              (picture.end.seconds() - picture.begin.seconds());
        if (!(fraction > 0 && fraction < 1)) {
            continue;
        }
        auto same = std::find_if(adjacent.begin(), adjacent.end(), [&](const auto& existing) {
            return media_source::sameVideoInput(existing.config, request.config) &&
                   !(existing.time < picture.end) && !(picture.end < existing.time);
        });
        read.next = size_t(same - adjacent.begin());
        read.nextWeight = fraction;
        if (same == adjacent.end()) {
            adjacent.push_back({request.config, picture.end, 0, request.earliest});
        }
    }
    if (!adjacent.empty()) {
        impl_->scheduler.run(
            adjacent, context, impl_->options.parallel,
            impl_->options.errorPolicy == CompositionErrorPolicy::Preview
        );
    }
    const auto assemble = std::chrono::steady_clock::now();
    output.dispatchNs = std::chrono::duration_cast<std::chrono::nanoseconds>(assemble - dispatch).count();
    for (const auto& request : requests) {
        output.queueNs = std::max(output.queueNs, request.queueNs);
        output.sourceNs = std::max(output.sourceNs, request.sourceNs);
    }
    if (requests.empty()) {
        impl_->scheduler.pool.releasePictures();
    }
    size_t index = 0;
    for (const auto& sample : samples) {
        if (sample.hidden) {
            continue;
        }
        const auto& track = impl_->snapshot->tracks[sample.trackIndex];
        const auto& clip = track.clips[sample.clipIndex];
        auto& read = layers[index++];
        DecodeRequest graphic;
        const bool still = isGraphic(clip.visualSnapshot.mediaType);
        if (still) {
            try {
                graphic.time = {sample.clipLocalFrame, output.targetTimeBase};
                graphic.result.value = {
                    impl_->graphic(clip, context.generation),
                    {0, output.targetTimeBase},
                    {clip.durationFrames, output.targetTimeBase}
                };
            } catch (const std::exception& e) {
                graphic.result = {Status::Failure, {}, e.what()};
            }
        }
        auto& request = still ? graphic : requests[read.primary];
        auto& result = request.result;
        if (result.status == Status::Cancelled || cancelled(context)) {
            return {Status::Cancelled};
        }
        if (result.status == Status::Failure) {
            if (impl_->failure(clip.id, clip.sourcePath, result.error, error) == Status::Failure) {
                return {
                    Status::Failure, {}, error + " on track " + track.id + " frame " + std::to_string(frame)
                };
            }
            output.degraded = true;
        }
        std::vector<TemporalPicture> temporal;
        bool missing = false;
        for (auto& dep : read.dependencies) {
            const auto& picture = requests[dep.slot].result;
            if (picture.status == Status::Cancelled || cancelled(context)) {
                return {Status::Cancelled};
            }
            if (!picture || !picture.value.frame || picture.value.approximate) {
                const auto message = "Missing temporal picture at offset " +
                                     std::to_string(dep.picture.offset) + " " + picture.error;
                if (impl_->failure(clip.id, clip.sourcePath, message, error) == Status::Failure) {
                    return {Status::Failure, {}, error};
                }
                output.degraded = missing = true;
                break;
            }
            dep.picture.frame = picture.value.frame;
            temporal.push_back(std::move(dep.picture));
        }
        if (missing) {
            continue;
        }
        auto image = result.value.frame;
        const auto errorSeconds =
            image && result.value.approximate ? request.time.seconds() - result.value.begin.seconds() : 0.0;
        output.approximate |= result.value.approximate;
        output.maxSourceErrorSeconds = std::max(output.maxSourceErrorSeconds, errorSeconds);
        if (output.sourceMode) {
            output.source = std::move(image);
            output.clipId = clip.id;
            output.mediaRef = clip.mediaRef;
            output.clipLocalFrame = sample.clipLocalFrame;
        } else if (image) {
            SampledClipAppearance appearance;
            if (!impl_->appearanceTracks.at(clip.id).sample(sample.clipLocalFrame, appearance, &error)) {
                return {Status::Failure, {}, "Invalid clip appearance: " + clip.id + ": " + error};
            }
            output.layers.push_back(
                {std::move(image), track.id, clip.id, sample.clipLocalFrame, appearance.opacity,
                 result.value.approximate, errorSeconds, std::move(temporal), request.time,
                 result.value.begin, result.value.end}
            );
            if (read.next) {
                const auto& other = adjacent[*read.next].result;
                if (other.status == Status::Cancelled || cancelled(context)) {
                    return {Status::Cancelled};
                }
                if (other && other.value.covers(result.value.end) && !other.value.approximate) {
                    output.layers.back().nextFrame = other.value.frame;
                    output.layers.back().nextWeight = read.nextWeight;
                } else if (other.status != Status::End) {
                    if (impl_->failure(
                            clip.id, clip.sourcePath, "Missing blend frame: " + other.error, error
                        ) == Status::Failure) {
                        return {Status::Failure, {}, error};
                    }
                    output.degraded = true;
                }
            }
        }
    }
    if (cancelled(context)) {
        return {Status::Cancelled, {}, {}};
    }
    output.blank = output.sourceMode ? !output.source : output.layers.empty();
    output.assemblyNs =
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - assemble)
            .count();
    return {Status::Succeeded, std::move(output), {}};
}

CompositionExecutor::AudioResult
CompositionExecutor::audioSamples(int64_t begin, int64_t end, Context context) {
    if (cancelled(context)) {
        return {Status::Cancelled, {}, {}};
    }
    if (!impl_->snapshot) {
        return {Status::Failure, {}, "Composition is not open"};
    }
    if (begin < 0 || end < begin || end - begin > kMaxAudioRequest) {
        return {Status::Failure, {}, "Invalid audio range (maximum 1048576 samples per call)"};
    }
    if (begin >= impl_->info.audioSampleCount) {
        return {Status::End, {}, {}};
    }
    end = std::min(end, impl_->info.audioSampleCount);
    auto output = std::make_shared<AudioFrame>();
    output->setSpec(impl_->info.settings.audioSpec());
    output->setSamples(static_cast<int>(end - begin), true);
    output->setPosition(begin);
    output->clear();
    const auto& plan = *impl_->snapshot;
    std::string error;
    for (int64_t cursor = begin; cursor < end;) {
        if (cancelled(context)) {
            return {Status::Cancelled, {}, {}};
        }

        int64_t stop = std::min(end, cursor + std::min(kMixBlock, end - cursor));
        std::vector<std::pair<const CompositionTrack*, const CompositionClip*>> active;
        for (const auto& track : plan.tracks) {
            stop = impl_->boundary(track.clips, cursor, stop);
            size_t index = 0;
            if (const auto* clip = impl_->clipAt(track.clips, cursor, index)) {
                if (track.muted) {
                    continue;
                }
                active.emplace_back(&track, clip);
                if (clip->speed > 1.0) {
                    stop = std::min(
                        stop,
                        cursor + static_cast<int64_t>(std::max(1.0, std::floor(kMixBlock / clip->speed)))
                    );
                }
            }
        }
        for (const auto& contribution : active) {
            const auto status = impl_->mixContribution(
                *contribution.first, *contribution.second, cursor, stop, *output, begin, context, error
            );
            if (status == Status::Cancelled) {
                return {status, {}, {}};
            }
            if (status == Status::Failure) {
                return {
                    status,
                    {},
                    error + " on track " + contribution.first->id + " [" + std::to_string(cursor) + ", " +
                        std::to_string(stop) + ")"
                };
            }
        }
        cursor = stop;
    }
    for (int channel = 0; channel < output->spec().channels; ++channel) {
        for (int sample = 0; sample < output->samples(); ++sample) {
            output->sampleRw(channel, sample) = std::clamp(output->sampleRo(channel, sample), -1.0f, 1.0f);
        }
    }
    if (cancelled(context)) {
        return {Status::Cancelled, {}, {}};
    }
    return {Status::Succeeded, std::move(output), {}, !error.empty()};
}
} // namespace heisenberg
