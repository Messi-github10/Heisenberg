#include "EditorViewModel.hpp"

#include <Common/Stream.hpp>
#include <Media/Graphics/GraphicSource.hpp>
#include <Media/Demuxer/DemuxerFactory.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <unordered_set>

namespace heisenberg {
namespace {

void setError(std::string* error, const std::string& message) {
    if (error) {
        *error = message;
    }
}

std::string utf8(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.c_str()), value.size()};
}

std::string addTrackToCandidate(Timeline& candidate, ClipType type) {
    Track track;
    track.id = makeUuid();
    track.type = type;
    const std::string id = track.id;
    if (type == ClipType::Video) {
        const auto firstVideo =
            std::find_if(candidate.tracks.begin(), candidate.tracks.end(), [](const Track& value) {
                return value.type == ClipType::Video;
            });
        candidate.tracks.insert(
            firstVideo == candidate.tracks.end() ? candidate.tracks.begin() : firstVideo, std::move(track)
        );
    } else {
        const auto lastAudio =
            std::find_if(candidate.tracks.rbegin(), candidate.tracks.rend(), [](const Track& value) {
                return value.type == ClipType::Audio;
            });
        candidate.tracks.insert(
            lastAudio == candidate.tracks.rend() ? candidate.tracks.end() : lastAudio.base(), std::move(track)
        );
    }
    return id;
}

bool addChecked(int64_t left, int64_t right, int64_t& result) {
    if ((right > 0 && left > std::numeric_limits<int64_t>::max() - right) ||
        (right < 0 && left < std::numeric_limits<int64_t>::min() - right)) {
        return false;
    }
    result = left + right;
    return true;
}

} // namespace

struct EditorViewModel::Impl {
    bool hardwareDecode = false;
    std::string packageDir;
    EditorViewModelTimelines timelines;
    MediaManifest manifest;
    uint64_t revision = 0;
    uint64_t documentRevision = 0;

    struct ClipEffectsTransaction {
        std::string clipId;
        Timeline before;
    };

    std::optional<ClipEffectsTransaction> effectsTransaction;

    struct ClipAppearanceTransaction {
        std::string clipId;
        int64_t localFrame = 0;
        Timeline before;
        std::array<bool, 5> explicitKeyActions{};
    };

    std::optional<ClipAppearanceTransaction> appearanceTransaction;

    void documentChanged() {
        documentRevision = ++revision;
    }

    Timeline* active() {
        return timelines.activeTimeline();
    }

    const Timeline* active() const {
        return timelines.activeTimeline();
    }

    Track* track() {
        return timelines.activeTrack();
    }

    const Track* track() const {
        return timelines.activeTrack();
    }
};

namespace {
bool shiftJsonKeyframeTracks(JsonValue& value, int64_t shift);
bool shiftTrackPayload(std::optional<KeyframeTrackPayload>& payload, int64_t shift);

// Adjust the source edge corresponding to a timeline edge. Never round a
// half-speed cut to a whole source frame, including when trimming in reverse.
bool adjustSourceTrim(Clip& clip, TrimEdge edge, int64_t removed) {
    if (isGraphic(clip.mediaType) || !removed) {
        return true;
    }
    const bool head = (edge == TrimEdge::Left) != clip.reverse;
    auto& whole = head ? clip.trimStartFrame : clip.trimEndFrame;
    auto& fraction = head ? clip.trimStartFraction : clip.trimEndFraction;
    auto delta = static_cast<double>(removed) * clip.speed + fraction;
    if (!head) {
        // A newly cut source tail no longer contains the old unused interval.
        delta += clip.retimeRemainder;
        clip.retimeRemainder = 0;
    }
    if (!std::isfinite(delta) || delta <= double(INT64_MIN) || delta >= double(INT64_MAX)) {
        return false;
    }
    if (std::abs(delta - std::round(delta)) < 1e-9) {
        delta = std::round(delta);
    }
    const auto integral = std::floor(delta);
    if (!addChecked(whole, static_cast<int64_t>(integral), whole) || whole < 0) {
        return false;
    }
    fraction = delta - integral;
    return true;
}

std::optional<std::pair<Clip, Clip>> splitValue(const Clip& source, int64_t atFrame) {
    if (atFrame <= source.startFrame || atFrame >= source.endFrame()) {
        return std::nullopt;
    }
    const int64_t offset = atFrame - source.startFrame;
    Clip left = source, right = source;
    left.durationFrames = offset;
    if (!adjustSourceTrim(left, TrimEdge::Right, source.durationFrames - offset)) {
        return std::nullopt;
    }
    left.fadeOutFrames = 0;
    right.id = makeUuid();
    right.startFrame = atFrame;
    right.durationFrames = source.durationFrames - offset;
    if (!adjustSourceTrim(right, TrimEdge::Left, offset)) {
        return std::nullopt;
    }
    right.fadeInFrames = 0;
#define SPLIT_TRACK(field)                                                                                   \
    if (!shiftTrackPayload(right.field, -offset))                                                            \
        return std::nullopt;
    SPLIT_TRACK(opacityTrack);
    SPLIT_TRACK(positionTrack);
    SPLIT_TRACK(scaleTrack);
    SPLIT_TRACK(rotationTrack);
    SPLIT_TRACK(cropTrack);
    SPLIT_TRACK(volumeTrack);
#undef SPLIT_TRACK
    if (source.wordTimings) {
        left.wordTimings = std::vector<WordTiming>{};
        right.wordTimings = std::vector<WordTiming>{};
        for (WordTiming timing : *source.wordTimings) {
            if (timing.startFrame < offset) {
                timing.endFrame = std::min(timing.endFrame, offset);
                if (timing.startFrame < timing.endFrame) {
                    left.wordTimings->push_back(timing);
                }
            }
        }
        for (WordTiming timing : *source.wordTimings) {
            timing.startFrame = std::max<int64_t>(timing.startFrame, offset) - offset;
            timing.endFrame -= offset;
            if (timing.startFrame < timing.endFrame && timing.endFrame > 0) {
                right.wordTimings->push_back(std::move(timing));
            }
        }
    }
    if (right.effects && !shiftJsonKeyframeTracks(*right.effects, -offset)) {
        return std::nullopt;
    }
    left.clampTimedPayloadsToDuration();
    right.clampTimedPayloadsToDuration();
    return std::make_pair(std::move(left), std::move(right));
}

void setDuration(Clip& clip, int64_t duration) {
    clip.durationFrames = duration;
    clip.clampFadesToDuration();
}

bool shiftJsonKeyframeTracks(JsonValue& value, int64_t shift) {
    // A duration-only edit must leave opaque payloads exactly as imported.
    if (shift == 0) {
        return true;
    }
    if (value.is_array()) {
        for (JsonValue& child : value) {
            if (!shiftJsonKeyframeTracks(child, shift)) {
                return false;
            }
        }
        return true;
    }
    if (!value.is_object()) {
        return true;
    }
    auto keyframes = value.find("keyframes");
    if (keyframes != value.end() && keyframes->is_array()) {
        for (JsonValue& keyframe : *keyframes) {
            if (!keyframe.is_object() || !keyframe.contains("frame")) {
                continue;
            }
            JsonValue& storedFrame = keyframe["frame"];
            if (!storedFrame.is_number_integer()) {
                continue;
            }
            // is_number_integer() also accepts unsigned JSON integers. Values
            // outside signed frame space are opaque, not negative frame anchors.
            if (storedFrame.is_number_unsigned() &&
                storedFrame.get<uint64_t>() > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
                continue;
            }
            int64_t frame = 0;
            if (!addChecked(storedFrame.get<int64_t>(), shift, frame)) {
                return false;
            }
            storedFrame = frame;
        }
    }
    for (auto it = value.begin(); it != value.end(); ++it) {
        if (it.key() != "keyframes" && !shiftJsonKeyframeTracks(it.value(), shift)) {
            return false;
        }
    }
    return true;
}

bool shiftTrackPayload(std::optional<KeyframeTrackPayload>& payload, int64_t shift) {
    if (!payload || !payload->value.is_object() || !payload->value.contains("keyframes") ||
        !payload->value["keyframes"].is_array()) {
        return true;
    }
    return shiftJsonKeyframeTracks(payload->value, shift);
}

bool shiftClipTimedPayloads(Clip& clip, int64_t shift) {
#define SHIFT_TRACK(field)                                                                                   \
    if (!shiftTrackPayload(clip.field, shift))                                                               \
    return false
    SHIFT_TRACK(opacityTrack);
    SHIFT_TRACK(positionTrack);
    SHIFT_TRACK(scaleTrack);
    SHIFT_TRACK(rotationTrack);
    SHIFT_TRACK(cropTrack);
    SHIFT_TRACK(volumeTrack);
#undef SHIFT_TRACK
    if (clip.effects && !shiftJsonKeyframeTracks(*clip.effects, shift)) {
        return false;
    }
    if (clip.wordTimings) {
        std::vector<WordTiming> kept;
        for (WordTiming timing : *clip.wordTimings) {
            int64_t start = 0, end = 0;
            if (!addChecked(timing.startFrame, shift, start) || !addChecked(timing.endFrame, shift, end)) {
                continue;
            }
            start = std::max<int64_t>(0, start);
            end = std::min<int64_t>(clip.durationFrames, end);
            if (start >= end) {
                continue;
            }
            timing.startFrame = start;
            timing.endFrame = end;
            kept.push_back(std::move(timing));
        }
        *clip.wordTimings = std::move(kept);
    }
    return true;
}

std::optional<std::vector<std::string>>
clearRegion(Track& track, int64_t start, int64_t end, const std::unordered_set<std::string>& excluded = {}) {
    std::vector<std::string> changed;
    std::vector<Clip> output;
    for (Clip clip : track.clips) {
        if (excluded.count(clip.id) || clip.endFrame() <= start || clip.startFrame >= end) {
            output.push_back(std::move(clip));
            continue;
        }
        changed.push_back(clip.id);
        if (clip.startFrame >= start && clip.endFrame() <= end) {
            continue;
        }
        if (clip.startFrame < start && clip.endFrame() > end) {
            auto first = splitValue(clip, start);
            auto second = first ? splitValue(first->second, end) : std::nullopt;
            if (!first || !second) {
                return std::nullopt;
            }
            output.push_back(std::move(first->first));
            changed.push_back(second->second.id);
            output.push_back(std::move(second->second));
            continue;
        }
        if (clip.startFrame < start) {
            const int64_t newDuration = start - clip.startFrame;
            if (!adjustSourceTrim(clip, TrimEdge::Right, clip.durationFrames - newDuration)) {
                return std::nullopt;
            }
            setDuration(clip, newDuration);
            if (!shiftClipTimedPayloads(clip, 0)) {
                return std::nullopt;
            }
            output.push_back(std::move(clip));
            continue;
        }
        const int64_t trimAmount = end - clip.startFrame;
        if (!adjustSourceTrim(clip, TrimEdge::Left, trimAmount)) {
            return std::nullopt;
        }
        clip.startFrame = end;
        setDuration(clip, clip.durationFrames - trimAmount);
        if (!shiftClipTimedPayloads(clip, -trimAmount)) {
            return std::nullopt;
        }
        output.push_back(std::move(clip));
    }
    track.clips = std::move(output);
    track.sortClips();
    return changed;
}
} // namespace

EditorViewModel::EditorViewModel() : impl_(std::make_unique<Impl>()) {}

EditorViewModel::~EditorViewModel() = default;

void EditorViewModel::setHardwareDecode(bool enabled) {
    impl_->hardwareDecode = enabled;
}

void EditorViewModel::setProfile(TimelineSettings settings) {
    applyTimelineSettings(settings);
}

const EditorViewModelTimelines& EditorViewModel::timelines() const {
    return impl_->timelines;
}

uint64_t EditorViewModel::revision() const {
    return impl_->revision;
}

uint64_t EditorViewModel::documentRevision() const {
    return impl_->documentRevision;
}

bool EditorViewModel::hasPendingDocumentTransaction() const {
    return impl_->effectsTransaction.has_value() || impl_->appearanceTransaction.has_value();
}

bool EditorViewModel::hasClipEffectsTransaction() const {
    return impl_->effectsTransaction.has_value();
}

EditResult EditorViewModel::applyTimelineSettings(const TimelineSettings& settings) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    auto* timeline = impl_->active();
    if (!timeline) {
        return {EditStatus::Invalid, {}, "active timeline is required"};
    }
    Timeline candidate = *timeline;
    std::string error;
    if (!candidate.applySettings(settings, &error)) {
        return {EditStatus::Invalid, {}, error};
    }
    if (candidate == *timeline) {
        return {EditStatus::NoOp, {}, {}};
    }
    const Timeline before = *timeline;
    *timeline = std::move(candidate);
    impl_->timelines.undo_.push_back({timeline->id, before, *timeline, "Timeline Settings"});
    impl_->timelines.redo_.clear();
    impl_->documentChanged();
    return {EditStatus::Changed, {timeline->id}, {}};
}

bool EditorViewModel::importMedia(const std::string& path, std::string* error) {
    if (hasPendingDocumentTransaction()) {
        setError(error, "document transaction is pending");
        return false;
    }
    const Timeline* timeline = impl_->active();
    if (!timeline || path.empty()) {
        setError(error, "media path and active timeline are required");
        return false;
    }
    std::error_code code;
    if (!std::filesystem::exists(std::filesystem::u8path(path), code)) {
        setError(error, "media file was not found");
        return false;
    }
    auto demux = demuxer::createDemuxer();
    if (demux->open(path) < 0) {
        setError(error, "Cannot read media file");
        return false;
    }
    const Stream* video = nullptr;
    bool hasAudio = false;
    double streamDuration = 0.0;
    for (const auto& stream : demux->streams()) {
        const bool usableVideo = stream.isVideo() && !stream.attachedPicture;
        if (usableVideo && !video) {
            video = &stream;
        }
        if (stream.isAudio()) {
            hasAudio = true;
        }
        if ((usableVideo || stream.isAudio()) && stream.durationKnown) {
            const double seconds = stream.codec.toSeconds(stream.duration);
            if (std::isfinite(seconds) && seconds > streamDuration) {
                streamDuration = seconds;
            }
        }
    }
    if (!video && !hasAudio) {
        setError(error, "Media has no usable video or audio stream");
        return false;
    }
    const bool image = video && !hasAudio && graphics::isStillPath(path);
    double duration = image ? graphics::defaultSeconds : demux->duration();
    if (!std::isfinite(duration) || duration <= 0.0) {
        duration = streamDuration;
    }
    if (!std::isfinite(duration) || duration <= 0.0) {
        setError(error, "Media duration is unavailable");
        return false;
    }
    MediaManifestEntry entry;
    entry.id = makeUuid();
    entry.name = utf8(std::filesystem::u8path(path).stem());
    entry.type = image ? ClipType::Image : video ? ClipType::Video : ClipType::Audio;
    entry.source = {MediaSource::Kind::External, path};
    entry.duration = duration;
    if (video) {
        entry.sourceWidth = video->codec.width();
        entry.sourceHeight = video->codec.height();
        if (std::isfinite(video->codec.fps()) && video->codec.fps() > 0.0) {
            entry.sourceFPS = video->codec.fps();
        }
    }
    entry.hasAudio = hasAudio;
    if (!impl_->manifest.add(std::move(entry), error)) {
        return false;
    }
    impl_->documentChanged();
    return true;
}

const ProjectFile& EditorViewModel::project() const {
    return impl_->timelines.project();
}

const MediaManifest& EditorViewModel::manifest() const {
    return impl_->manifest;
}

MediaResolver EditorViewModel::resolver() const {
    return MediaResolver(impl_->manifest, impl_->packageDir);
}

const Timeline* EditorViewModel::activeTimeline() const {
    return impl_->active();
}

const Track* EditorViewModel::activeTrack() const {
    return impl_->track();
}

const std::string& EditorViewModel::projectDir() const {
    return impl_->packageDir;
}

ProjectCompatibility EditorViewModel::compatibility() const {
    const Timeline* timeline = impl_->active();
    if (!timeline) {
        return {CompatibilityLevel::Unsupported, {"project has no active timeline"}};
    }
    return compatibilityFor(*timeline);
}

std::vector<MediaAsset> EditorViewModel::assets() const {
    std::vector<MediaAsset> result;
    MediaResolver lookup(impl_->manifest, impl_->packageDir);
    for (const MediaManifestEntry& entry : impl_->manifest.entries()) {
        result.push_back(lookup.asset(entry.id));
    }
    return result;
}

EditResult EditorViewModel::addTextClip(
    std::string text,
    bool subtitle,
    int64_t start,
    int64_t duration,
    JsonValue style
) {
    const auto* timeline = impl_->active();
    if (!timeline || hasPendingDocumentTransaction() || text.empty() || !style.is_object() || start < 0 ||
        duration <= 0 || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Invalid, {}, "Invalid text, duration or timeline"};
    }
    Timeline candidate = *timeline;
    const auto track = addTrackToCandidate(candidate, ClipType::Video);
    Clip clip;
    clip.id = makeUuid();
    clip.mediaRef = "graphic:" + clip.id;
    clip.mediaType = clip.sourceClipType = subtitle ? ClipType::Subtitle : ClipType::Text;
    clip.audioSelection.mode = AudioSelection::Mode::Disabled;
    clip.startFrame = start;
    clip.durationFrames = duration;
    clip.textContent = std::move(text);
    clip.textStyle = std::move(style);
    candidate.trackById(track)->clips.push_back(clip);
    return commitTimelineEdit(
        std::move(candidate), {track, clip.id}, subtitle ? "Add Subtitle" : "Add Title"
    );
}

EditResult EditorViewModel::editTextClip(const std::string& id, std::string text, JsonValue style) {
    if (!impl_->active() || hasPendingDocumentTransaction() || text.empty() || !style.is_object()) {
        return {EditStatus::Invalid, {}, "Invalid text or timeline"};
    }
    Timeline candidate = *impl_->active();
    auto* clip = candidate.clipById(id);
    if (!clip || !isTitle(clip->mediaType)) {
        return {EditStatus::Invalid, {}, "Select a title or subtitle"};
    }
    clip->textContent = std::move(text);
    clip->textStyle = std::move(style);
    return commitTimelineEdit(std::move(candidate), {id}, "Edit Text");
}

EditResult EditorViewModel::setPlayback(const std::string& id, double speed, bool reverse, bool blendFrames) {
    if (!impl_->active() || hasPendingDocumentTransaction() || !std::isfinite(speed) || speed <= 0) {
        return {EditStatus::Invalid, {}, "Invalid playback rate or timeline"};
    }
    Timeline candidate = *impl_->active();
    auto* clip = candidate.clipById(id);
    if (!clip || (clip->mediaType != ClipType::Video && clip->mediaType != ClipType::Audio)) {
        return {EditStatus::Invalid, {}, "Playback speed requires a video or audio clip"};
    }
    if (clip->speed != speed) {
        const auto sourceSpan = double(clip->durationFrames) * clip->speed + clip->retimeRemainder;
        const auto frames = std::floor(sourceSpan / speed + 1e-9);
        if (!(frames >= 1 && frames < double(INT64_MAX))) {
            return {EditStatus::Invalid, {}, "Playback duration is out of range"};
        }
        setDuration(*clip, int64_t(frames));
        clip->retimeRemainder = std::max(0., sourceSpan - frames * speed);
        clip->speed = speed;
    }
    clip->reverse = reverse;
    clip->blendFrames = blendFrames && clip->mediaType == ClipType::Video;
    return commitTimelineEdit(std::move(candidate), {id}, "Change Playback");
}

EditResult EditorViewModel::placeClip(
    const std::string& mediaRef,
    int64_t startFrame,
    int64_t durationFrames,
    int64_t trimStartFrame,
    const std::string& targetTrackId,
    bool createNewTrack
) {
    return placeClipInternal(
        mediaRef, startFrame, durationFrames, trimStartFrame, targetTrackId, false, createNewTrack
    );
}

EditResult EditorViewModel::insertClip(
    const std::string& mediaRef,
    int64_t startFrame,
    int64_t durationFrames,
    int64_t trimStartFrame,
    const std::string& targetTrackId,
    bool createNewTrack
) {
    return placeClipInternal(
        mediaRef, startFrame, durationFrames, trimStartFrame, targetTrackId, true, createNewTrack
    );
}

EditResult EditorViewModel::placeClipInternal(
    const std::string& mediaRef,
    int64_t startFrame,
    int64_t durationFrames,
    int64_t trimStartFrame,
    const std::string& targetTrackId,
    bool insert,
    bool createNewTrack
) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    if (createNewTrack && !targetTrackId.empty()) {
        return {EditStatus::Invalid, {}, "target track and new track cannot both be requested"};
    }
    Timeline* timeline = impl_->active();
    const MediaManifestEntry* media = impl_->manifest.find(mediaRef);
    if (!timeline || !media) {
        return {EditStatus::Invalid, {}, "mediaRef was not found"};
    }
    const auto trackType = owningTrack(media->type);
    if (createNewTrack && trackType != ClipType::Video) {
        return {EditStatus::Unsupported, {}, "new-track placement requires video media"};
    }
    if ((media->type != ClipType::Video && media->type != ClipType::Audio) &&
        (media->type != ClipType::Image || !graphics::isStillPath(media->source.path))) {
        return {EditStatus::Unsupported, {}, "unsupported track media or still image format"};
    }
    if (compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    if (!targetTrackId.empty()) {
        const Track* target = timeline->trackById(targetTrackId);
        if (!target) {
            return {EditStatus::Invalid, {}, "target track was not found"};
        }
        if (target->type != trackType) {
            return {EditStatus::Invalid, {}, "media type does not match target track"};
        }
    }
    if (startFrame < 0 || trimStartFrame < 0) {
        return {EditStatus::Invalid, {}, "frame values must be non-negative"};
    }
    const double sourceFrames = media->duration * timeline->fps;
    if (!std::isfinite(sourceFrames) || sourceFrames < 0 ||
        sourceFrames >= static_cast<double>(std::numeric_limits<int64_t>::max())) {
        return {EditStatus::Invalid, {}, "media duration cannot be represented in timeline frames"};
    }
    int64_t sourceDuration = std::llround(sourceFrames);
    if (media->type == ClipType::Image && durationFrames > 0 &&
        !addChecked(durationFrames, trimStartFrame, sourceDuration)) {
        return {EditStatus::Invalid, {}, "still image duration overflows"};
    }
    if (trimStartFrame > sourceDuration) {
        return {EditStatus::Invalid, {}, "clip range exceeds the source duration"};
    }
    if (durationFrames < 0) {
        durationFrames = sourceDuration - trimStartFrame;
    }
    if (durationFrames <= 0) {
        return {EditStatus::Invalid, {}, "clip duration must be positive"};
    }
    if (durationFrames > sourceDuration - trimStartFrame) {
        return {EditStatus::Invalid, {}, "clip range exceeds the source duration"};
    }

    int64_t endFrame = 0;
    if (!addChecked(startFrame, durationFrames, endFrame)) {
        return {EditStatus::Invalid, {}, "clip range overflows"};
    }
    if (endFrame == std::numeric_limits<int64_t>::max()) {
        return {EditStatus::Invalid, {}, "clip timing is invalid"};
    }
    Timeline candidate = *timeline;
    std::vector<std::string> affected;
    Track* track = nullptr;
    if (createNewTrack) {
        const std::string id = addTrackToCandidate(candidate, trackType);
        track = candidate.trackById(id);
        affected.push_back(id);
    } else {
        track = targetTrackId.empty() ? nullptr : candidate.trackById(targetTrackId);
        if (!track) {
            for (Track& existing : candidate.tracks) {
                if (existing.type == trackType) {
                    track = &existing;
                    break;
                }
            }
        }
        if (!track) {
            const std::string id = addTrackToCandidate(candidate, trackType);
            track = candidate.trackById(id);
        }
    }
    if (insert) {
        // Check every shifted range before splitting or shifting existing clips.
        // INT64_MAX is reserved by Clip::endFrame() for an invalid range.
        for (const Clip& existing : track->clips) {
            if (existing.endFrame() <= startFrame) {
                continue;
            }
            int64_t shiftedStart = 0, shiftedEnd = 0;
            if (!addChecked(std::max(existing.startFrame, startFrame), durationFrames, shiftedStart) ||
                !addChecked(existing.endFrame(), durationFrames, shiftedEnd) ||
                shiftedEnd == std::numeric_limits<int64_t>::max()) {
                return {EditStatus::Invalid, {}, "insert would overflow a shifted clip range"};
            }
        }
        std::vector<Clip> output;
        output.reserve(track->clips.size() + 1);
        for (Clip existing : track->clips) {
            if (existing.startFrame < startFrame && existing.endFrame() > startFrame) {
                auto split = splitValue(existing, startFrame);
                if (!split) {
                    return {EditStatus::Invalid, {}, "keyframe frame shift overflows"};
                }
                affected.push_back(existing.id);
                affected.push_back(split->second.id);
                split->second.startFrame = endFrame;
                output.push_back(std::move(split->first));
                output.push_back(std::move(split->second));
            } else {
                if (existing.startFrame >= startFrame) {
                    // The preflight checked both this addition and its end.
                    existing.startFrame += durationFrames;
                    affected.push_back(existing.id);
                }
                output.push_back(std::move(existing));
            }
        }
        track->clips = std::move(output);
    } else {
        const auto cleared = clearRegion(*track, startFrame, endFrame);
        if (!cleared) {
            return {EditStatus::Invalid, {}, "keyframe frame shift overflows"};
        }
        affected.insert(affected.end(), cleared->begin(), cleared->end());
    }
    Clip clip;
    clip.id = makeUuid();
    clip.mediaRef = mediaRef;
    clip.mediaType = media->type;
    clip.sourceClipType = media->type;
    if (isGraphic(clip.mediaType)) {
        clip.audioSelection.mode = AudioSelection::Mode::Disabled;
    }
    clip.startFrame = startFrame;
    clip.durationFrames = durationFrames;
    clip.trimStartFrame = trimStartFrame;
    clip.trimEndFrame = sourceDuration - trimStartFrame - durationFrames;
    track->clips.push_back(clip);
    track->sortClips();
    std::string error;
    if (!validateTimeline(candidate, &error)) {
        return {EditStatus::Invalid, {}, error};
    }
    const Timeline before = *timeline;
    *timeline = std::move(candidate);
    affected.push_back(clip.id);
    impl_->timelines.undo_.push_back(
        {timeline->id, before, *timeline, insert ? "Insert Clip" : "Place Clip"}
    );
    impl_->timelines.redo_.clear();
    impl_->documentChanged();
    return {EditStatus::Changed, std::move(affected), {}};
}

EditResult EditorViewModel::rippleDeleteClip(const std::string& clipId) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    const Track* track = timeline->trackForClip(clipId);
    if (!track) {
        return {EditStatus::Invalid, {}, "clip was not found"};
    }
    const Clip& removed = *track->clipById(clipId);
    const int64_t endFrame = removed.endFrame();
    const int64_t duration = removed.durationFrames;

    Timeline candidate = *timeline;
    Track& candidateTrack = *candidate.trackById(track->id);
    candidateTrack.clips.erase(
        std::remove_if(
            candidateTrack.clips.begin(), candidateTrack.clips.end(),
            [&](const Clip& clip) { return clip.id == clipId; }
        ),
        candidateTrack.clips.end()
    );
    std::vector<std::string> affected{clipId};
    for (Clip& clip : candidateTrack.clips) {
        if (clip.startFrame < endFrame) {
            continue;
        }
        int64_t shiftedStart = 0;
        if (!addChecked(clip.startFrame, -duration, shiftedStart) || shiftedStart < 0) {
            return {EditStatus::Invalid, {}, "ripple delete would overflow a shifted clip range"};
        }
        clip.startFrame = shiftedStart;
        affected.push_back(clip.id);
    }
    candidateTrack.sortClips();
    std::string error;
    if (!validateTimeline(candidate, &error)) {
        return {EditStatus::Invalid, {}, error};
    }
    const Timeline before = *timeline;
    *timeline = std::move(candidate);
    impl_->timelines.undo_.push_back({timeline->id, before, *timeline, "Ripple Delete Clip"});
    impl_->timelines.redo_.clear();
    impl_->documentChanged();
    return {EditStatus::Changed, std::move(affected), {}};
}

EditResult EditorViewModel::moveClip(
    const std::string& clipId,
    int64_t startFrame,
    const std::string& targetTrackId,
    bool createNewTrack
) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    if (createNewTrack && !targetTrackId.empty()) {
        return {EditStatus::Invalid, {}, "target track and new track cannot both be requested"};
    }
    const Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    const Track* source = timeline->trackForClip(clipId);
    if (!source) {
        return {EditStatus::Invalid, {}, "clip was not found"};
    }
    if (createNewTrack && source->type != ClipType::Video) {
        return {EditStatus::Unsupported, {}, "new-track moves require a video clip"};
    }
    const Track* target = targetTrackId.empty() ? source : timeline->trackById(targetTrackId);
    if (!target) {
        return {EditStatus::Invalid, {}, "target track was not found"};
    }
    if (target->type != source->type) {
        return {EditStatus::Invalid, {}, "clip type does not match target track"};
    }
    const Clip* current = source->clipById(clipId);
    if (startFrame < 0) {
        return {EditStatus::Invalid, {}, "target frame must be non-negative"};
    }
    if (!createNewTrack && current->startFrame == startFrame && source->id == target->id) {
        return {EditStatus::NoOp, {clipId}, {}};
    }
    int64_t endFrame = 0;
    if (!addChecked(startFrame, current->durationFrames, endFrame) ||
        endFrame == std::numeric_limits<int64_t>::max()) {
        return {EditStatus::Invalid, {}, "clip range overflows"};
    }
    Timeline candidate = *timeline;
    Clip moved = *current;
    std::vector<std::string> affected;
    const std::string destinationId =
        createNewTrack ? addTrackToCandidate(candidate, source->type) : target->id;
    if (createNewTrack) {
        affected.push_back(destinationId);
    }
    // Track insertion can invalidate candidate pointers; reacquire both owners by ID.
    auto& sourceClips = candidate.trackById(source->id)->clips;
    sourceClips.erase(
        std::remove_if(
            sourceClips.begin(), sourceClips.end(), [&](const Clip& value) { return value.id == clipId; }
        ),
        sourceClips.end()
    );
    Track& destination = *candidate.trackById(destinationId);
    const auto cleared = clearRegion(destination, startFrame, endFrame);
    if (!cleared) {
        return {EditStatus::Invalid, {}, "keyframe frame shift overflows"};
    }
    affected.insert(affected.end(), cleared->begin(), cleared->end());
    moved.startFrame = startFrame;
    destination.clips.push_back(std::move(moved));
    destination.sortClips();
    affected.push_back(clipId);
    return commitTimelineEdit(std::move(candidate), std::move(affected), "Move Clip");
}

EditResult EditorViewModel::moveClips(const std::vector<ClipMoveRequest>& moves, bool createNewTrack) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    const Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    if (moves.empty()) {
        return {EditStatus::NoOp, {}, {}};
    }

    struct PlannedMove {
        Clip clip;
        std::string targetId;
        int64_t start;
        int64_t end;
    };

    std::vector<PlannedMove> planned;
    planned.reserve(moves.size());
    std::unordered_set<std::string> selected;
    std::string newTrackSource;
    bool changed = createNewTrack;
    for (const auto& move : moves) {
        if (!selected.insert(move.clipId).second) {
            return {EditStatus::Invalid, {}, "duplicate clip move"};
        }
        if (createNewTrack && !move.targetTrackId.empty()) {
            return {EditStatus::Invalid, {}, "target track and new track cannot both be requested"};
        }
        const Track* source = timeline->trackForClip(move.clipId);
        if (!source) {
            return {EditStatus::Invalid, {}, "clip was not found"};
        }
        const Clip* clip = source->clipById(move.clipId);
        if (createNewTrack) {
            if (source->type != ClipType::Video || !isVisual(clip->mediaType)) {
                return {EditStatus::Unsupported, {}, "new-track moves require video clips"};
            }
            if (!newTrackSource.empty() && newTrackSource != source->id) {
                return {EditStatus::Invalid, {}, "new-track moves require one source track"};
            }
            newTrackSource = source->id;
        }
        const Track* target = move.targetTrackId.empty() ? source : timeline->trackById(move.targetTrackId);
        if (!target) {
            return {EditStatus::Invalid, {}, "target track was not found"};
        }
        if (target->type != owningTrack(clip->mediaType)) {
            return {EditStatus::Invalid, {}, "clip type does not match target track"};
        }
        if (move.startFrame < 0) {
            return {EditStatus::Invalid, {}, "target frame must be non-negative"};
        }
        int64_t end = 0;
        if (!addChecked(move.startFrame, clip->durationFrames, end) ||
            end == std::numeric_limits<int64_t>::max()) {
            return {EditStatus::Invalid, {}, "clip range overflows"};
        }
        changed = changed || move.startFrame != clip->startFrame || target->id != source->id;
        planned.push_back({*clip, createNewTrack ? std::string{} : target->id, move.startFrame, end});
    }

    // Sort intervals separately so results keep request order. Adjacent ranges may
    // touch, but two selected clips must never overwrite each other.
    std::vector<size_t> intervalOrder;
    intervalOrder.reserve(planned.size());
    for (size_t i = 0; i < planned.size(); ++i) {
        intervalOrder.push_back(i);
    }
    std::sort(intervalOrder.begin(), intervalOrder.end(), [&](size_t left, size_t right) {
        const auto& a = planned[left];
        const auto& b = planned[right];
        return a.targetId == b.targetId ? a.start < b.start : a.targetId < b.targetId;
    });
    for (size_t i = 1; i < intervalOrder.size(); ++i) {
        const auto& previous = planned[intervalOrder[i - 1]];
        const auto& current = planned[intervalOrder[i]];
        if (previous.targetId == current.targetId && current.start < previous.end) {
            return {EditStatus::Invalid, {}, "moved clip ranges overlap"};
        }
    }
    std::vector<std::string> affected;
    if (!changed) {
        for (const auto& move : moves) {
            affected.push_back(move.clipId);
        }
        return {EditStatus::NoOp, std::move(affected), {}};
    }

    Timeline candidate = *timeline;
    if (createNewTrack) {
        const std::string id = addTrackToCandidate(candidate, ClipType::Video);
        affected.push_back(id);
        for (auto& move : planned) {
            move.targetId = id;
        }
    }
    // Remove the whole selection first: swaps and overlapping source/destination
    // ranges must not trim payloads belonging to another selected clip.
    for (auto& track : candidate.tracks) {
        track.clips.erase(
            std::remove_if(
                track.clips.begin(), track.clips.end(),
                [&](const Clip& clip) { return selected.count(clip.id) != 0; }
            ),
            track.clips.end()
        );
    }
    for (size_t i = 0; i < intervalOrder.size();) {
        const auto& first = planned[intervalOrder[i++]];
        int64_t end = first.end;
        while (i < intervalOrder.size()) {
            const auto& next = planned[intervalOrder[i]];
            if (next.targetId != first.targetId || next.start != end) {
                break;
            }
            end = next.end;
            ++i;
        }
        const auto cleared = clearRegion(*candidate.trackById(first.targetId), first.start, end);
        if (!cleared) {
            return {EditStatus::Invalid, {}, "keyframe frame shift overflows"};
        }
        affected.insert(affected.end(), cleared->begin(), cleared->end());
    }
    std::unordered_set<std::string> destinations;
    for (auto& move : planned) {
        move.clip.startFrame = move.start;
        affected.push_back(move.clip.id);
        destinations.insert(move.targetId);
        candidate.trackById(move.targetId)->clips.push_back(std::move(move.clip));
    }
    for (const auto& id : destinations) {
        candidate.trackById(id)->sortClips();
    }
    // A destination clip can span several disjoint intervals; report its ID once.
    std::unordered_set<std::string> reported;
    affected.erase(
        std::remove_if(
            affected.begin(), affected.end(),
            [&](const std::string& id) { return !reported.insert(id).second; }
        ),
        affected.end()
    );
    return commitTimelineEdit(std::move(candidate), std::move(affected), "Move Clips");
}

EditResult EditorViewModel::splitClip(const std::string& clipId, int64_t atFrame) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    Track* track = timeline->trackForClip(clipId);
    if (!track) {
        return {EditStatus::Invalid, {}, "clip was not found"};
    }
    const Clip* current = track->clipById(clipId);
    if (!current) {
        return {EditStatus::Invalid, {}, "clip was not found"};
    }
    if (atFrame <= current->startFrame || atFrame >= current->endFrame()) {
        return {EditStatus::NoOp, {clipId}, "split frame must be inside the clip"};
    }
    const auto values = splitValue(*current, atFrame);
    if (!values) {
        return {EditStatus::Invalid, {}, "keyframe frame shift overflows"};
    }

    Timeline candidate = *timeline;
    Track& candidateTrack = *candidate.trackById(track->id);
    const auto found =
        std::find_if(candidateTrack.clips.begin(), candidateTrack.clips.end(), [&](const Clip& clip) {
            return clip.id == clipId;
        });
    *found = values->first;
    candidateTrack.clips.push_back(values->second);
    candidateTrack.sortClips();
    std::string error;
    if (!validateTimeline(candidate, &error)) {
        return {EditStatus::Invalid, {}, error};
    }
    const std::string rightId = values->second.id;
    const Timeline before = *timeline;
    *timeline = candidate;
    impl_->timelines.undo_.push_back({timeline->id, before, *timeline, "Split Clip"});
    impl_->timelines.redo_.clear();
    impl_->documentChanged();
    return {EditStatus::Changed, {clipId, rightId}, {}};
}

EditResult EditorViewModel::trimClip(const std::string& clipId, TrimEdge edge, int64_t deltaFrames) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    Track* track = timeline->trackForClip(clipId);
    if (!track) {
        return {EditStatus::Invalid, {}, "clip was not found"};
    }
    const Clip* original = track->clipById(clipId);
    if (!original) {
        return {EditStatus::Invalid, {}, "clip was not found"};
    }
    if (deltaFrames == 0) {
        return {EditStatus::NoOp, {clipId}, {}};
    }
    if (deltaFrames == std::numeric_limits<int64_t>::min()) {
        return {EditStatus::Invalid, {}, "trim frame arithmetic overflows"};
    }

    Timeline candidate = *timeline;
    Track& candidateTrack = *candidate.trackById(track->id);
    Clip snapshot = *candidateTrack.clipById(clipId);
    int64_t newDuration = 0;
    if (!addChecked(
            snapshot.durationFrames, edge == TrimEdge::Left ? -deltaFrames : deltaFrames, newDuration
        ) ||
        newDuration <= 0) {
        return {EditStatus::Invalid, {}, "trim would make clip duration non-positive"};
    }
    if (!adjustSourceTrim(snapshot, edge, edge == TrimEdge::Left ? deltaFrames : -deltaFrames)) {
        return {EditStatus::Invalid, {}, "trim exceeds the available source interval"};
    }
    int64_t newStart = snapshot.startFrame;
    int64_t newEnd = 0;
    if (edge == TrimEdge::Left) {
        if (!addChecked(snapshot.startFrame, deltaFrames, newStart) || newStart < 0) {
            return {EditStatus::Invalid, {}, "trim exceeds the available clip head"};
        }
        if (deltaFrames < 0 && !clearRegion(candidateTrack, newStart, snapshot.startFrame, {clipId})) {
            return {EditStatus::Invalid, {}, "keyframe frame shift overflows"};
        }
    } else {
        if (!addChecked(snapshot.startFrame, newDuration, newEnd)) {
            return {EditStatus::Invalid, {}, "trim exceeds the available clip tail"};
        }
        if (deltaFrames > 0 && !clearRegion(candidateTrack, snapshot.endFrame(), newEnd, {clipId})) {
            return {EditStatus::Invalid, {}, "keyframe frame shift overflows"};
        }
    }

    Clip* clip = candidateTrack.clipById(clipId);
    if (!clip) {
        return {EditStatus::Invalid, {}, "trim target was removed unexpectedly"};
    }
    clip->startFrame = newStart;
    clip->trimStartFrame = snapshot.trimStartFrame;
    clip->trimEndFrame = snapshot.trimEndFrame;
    clip->trimStartFraction = snapshot.trimStartFraction;
    clip->trimEndFraction = snapshot.trimEndFraction;
    clip->retimeRemainder = snapshot.retimeRemainder;
    setDuration(*clip, newDuration);
    if (!shiftClipTimedPayloads(*clip, edge == TrimEdge::Left ? -deltaFrames : 0)) {
        return {EditStatus::Invalid, {}, "keyframe frame shift overflows"};
    }
    candidateTrack.sortClips();
    std::string error;
    if (!validateTimeline(candidate, &error)) {
        return {EditStatus::Invalid, {}, error};
    }

    std::vector<std::string> affected{clipId};
    for (const Clip& beforeClip : track->clips) {
        const Clip* afterClip = candidateTrack.clipById(beforeClip.id);
        if (!afterClip || *afterClip != beforeClip) {
            affected.push_back(beforeClip.id);
        }
    }
    const Timeline before = *timeline;
    *timeline = std::move(candidate);
    impl_->timelines.undo_.push_back({timeline->id, before, *timeline, "Trim Clip"});
    impl_->timelines.redo_.clear();
    impl_->documentChanged();
    return {EditStatus::Changed, std::move(affected), {}};
}

EditResult EditorViewModel::removeClips(const std::vector<std::string>& clipIds) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    const std::unordered_set<std::string> requested(clipIds.begin(), clipIds.end());
    std::vector<std::string> affected;
    for (const Track& track : timeline->tracks) {
        for (const Clip& clip : track.clips) {
            if (requested.count(clip.id)) {
                affected.push_back(clip.id);
            }
        }
    }
    if (affected.empty()) {
        return {EditStatus::NoOp, {}, {}};
    }

    Timeline candidate = *timeline;
    for (Track& track : candidate.tracks) {
        track.clips.erase(
            std::remove_if(
                track.clips.begin(), track.clips.end(),
                [&](const Clip& clip) { return requested.count(clip.id) != 0; }
            ),
            track.clips.end()
        );
    }
    std::string error;
    if (!validateTimeline(candidate, &error)) {
        return {EditStatus::Invalid, {}, error};
    }
    const Timeline before = *timeline;
    *timeline = std::move(candidate);
    impl_->timelines.undo_.push_back(
        {timeline->id, before, *timeline, affected.size() == 1 ? "Remove Clip" : "Remove Clips"}
    );
    impl_->timelines.redo_.clear();
    impl_->documentChanged();
    return {EditStatus::Changed, std::move(affected), {}};
}

EditResult EditorViewModel::setClipAudio(
    const std::string& clipId,
    double volume,
    int64_t fadeInFrames,
    int64_t fadeOutFrames
) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    const Clip* current = timeline->clipById(clipId);
    if (!current) {
        return {EditStatus::Invalid, {}, "clip was not found"};
    }
    if (!std::isfinite(volume) || volume < 0.0 || volume > 2.0 || fadeInFrames < 0 || fadeOutFrames < 0 ||
        fadeInFrames > current->durationFrames || fadeOutFrames > current->durationFrames - fadeInFrames) {
        return {
            EditStatus::Invalid, {}, "volume must be between 0 and 2 and fades must fit the clip duration"
        };
    }
    if (current->volume == volume && current->fadeInFrames == fadeInFrames &&
        current->fadeOutFrames == fadeOutFrames) {
        return {
            EditStatus::NoOp,
            {clipId},
            compatibilityFor(*timeline).level == CompatibilityLevel::Warning
                ? "advanced clip fields are preserved; preview uses base volume and linear fades"
                : ""
        };
    }
    Timeline candidate = *timeline;
    Clip* clip = candidate.clipById(clipId);
    clip->volume = volume;
    if (clip->fadeInFrames != fadeInFrames) {
        clip->fadeInInterpolation = Interpolation::Linear;
    }
    if (clip->fadeOutFrames != fadeOutFrames) {
        clip->fadeOutInterpolation = Interpolation::Linear;
    }
    clip->fadeInFrames = fadeInFrames;
    clip->fadeOutFrames = fadeOutFrames;
    const bool preservedAutomation =
        clip->volumeTrack.has_value() ||
        (clip->fadeInFrames > 0 && clip->fadeInInterpolation != Interpolation::Linear) ||
        (clip->fadeOutFrames > 0 && clip->fadeOutInterpolation != Interpolation::Linear);
    std::string error;
    if (!validateTimeline(candidate, &error)) {
        return {EditStatus::Invalid, {}, error};
    }
    const Timeline before = *timeline;
    *timeline = std::move(candidate);
    impl_->timelines.undo_.push_back({timeline->id, before, *timeline, "Clip Audio"});
    impl_->timelines.redo_.clear();
    impl_->documentChanged();
    return {
        EditStatus::Changed,
        {clipId},
        preservedAutomation ? "audio automation is preserved; preview uses base volume and linear fades" : ""
    };
}

EditResult EditorViewModel::setColorSettings(const ColorSettings& settings) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    std::string error;
    if (!validateColorSettings(settings, &error)) {
        return {EditStatus::Invalid, {}, error};
    }
    if (!supportedColorSettings(settings)) {
        return {EditStatus::Unsupported, {}, "unsupported color settings version"};
    }
    auto& current = impl_->timelines.project_.colorSettings;
    if (current == settings) {
        return {EditStatus::NoOp, {}, {}};
    }
    EditorViewModelTimelines::UndoEntry entry;
    entry.name = "Color Settings";
    entry.colorBefore = current;
    entry.colorAfter = settings;
    current = settings;
    impl_->timelines.undo_.push_back(std::move(entry));
    impl_->timelines.redo_.clear();
    impl_->documentChanged();
    return {EditStatus::Changed, {}, {}};
}

EditResult EditorViewModel::setMediaInputColorSpace(const std::string& mediaRef, const std::string& space) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    if (!impl_->manifest.find(mediaRef)) {
        return {EditStatus::Invalid, {}, "mediaRef was not found"};
    }
    ColorSettings candidate = project().colorSettings;
    if (space.empty()) {
        candidate.inputColorSpaces.erase(mediaRef);
    } else {
        candidate.inputColorSpaces[mediaRef] = space;
    }
    auto result = setColorSettings(candidate);
    if (result.changed()) {
        result.affectedIds.push_back(mediaRef);
    }
    return result;
}

EditResult EditorViewModel::setClipEffects(const std::string& clipId, std::optional<JsonValue> effects) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    auto* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    const auto* current = timeline->clipById(clipId);
    if (!current) {
        return {EditStatus::Invalid, {}, "clip was not found"};
    }
    if (!isVisual(current->mediaType)) {
        return {EditStatus::Unsupported, {}, "video effects require a video clip"};
    }
    if (effects && !effects->is_array()) {
        return {EditStatus::Invalid, {}, "clip effects must be an array"};
    }
    if (current->effects == effects) {
        return {EditStatus::NoOp, {clipId}, {}};
    }
    Timeline candidate = *timeline;
    candidate.clipById(clipId)->effects = std::move(effects);
    const Timeline before = *timeline;
    *timeline = std::move(candidate);
    impl_->timelines.undo_.push_back({timeline->id, before, *timeline, "Clip Effects"});
    impl_->timelines.redo_.clear();
    impl_->documentChanged();
    return {EditStatus::Changed, {clipId}, {}};
}

EditResult EditorViewModel::beginClipEffectsTransaction(const std::string& clipId) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    const auto* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    const auto* clip = timeline->clipById(clipId);
    if (!clip) {
        return {EditStatus::Invalid, {}, "clip was not found"};
    }
    if (!isVisual(clip->mediaType)) {
        return {EditStatus::Unsupported, {}, "video effects require a video clip"};
    }
    impl_->effectsTransaction = Impl::ClipEffectsTransaction{clipId, *timeline};
    return {EditStatus::Changed, {clipId}, {}};
}

EditResult EditorViewModel::updateClipEffectsTransaction(std::optional<JsonValue> effects) {
    if (!hasClipEffectsTransaction()) {
        return {EditStatus::Invalid, {}, "no clip effects transaction is pending"};
    }
    if (effects && !effects->is_array()) {
        return {EditStatus::Invalid, {}, "clip effects must be an array"};
    }
    const auto& transaction = *impl_->effectsTransaction;
    auto* timeline = impl_->active();
    auto* clip =
        timeline && timeline->id == transaction.before.id ? timeline->clipById(transaction.clipId) : nullptr;
    if (!clip) {
        return {EditStatus::Invalid, {}, "transaction clip was not found"};
    }
    if (clip->effects == effects) {
        return {EditStatus::NoOp, {transaction.clipId}, {}};
    }
    clip->effects = std::move(effects);
    ++impl_->revision;
    return {EditStatus::Changed, {transaction.clipId}, {}};
}

EditResult EditorViewModel::commitClipEffectsTransaction() {
    if (!hasClipEffectsTransaction()) {
        return {EditStatus::NoOp, {}, {}};
    }
    const auto& transaction = *impl_->effectsTransaction;
    const auto* timeline = impl_->active();
    const auto* clip =
        timeline && timeline->id == transaction.before.id ? timeline->clipById(transaction.clipId) : nullptr;
    if (!clip) {
        return {EditStatus::Invalid, {}, "transaction clip was not found"};
    }
    const std::string clipId = transaction.clipId;
    const bool changed = clip->effects != transaction.before.clipById(clipId)->effects;
    if (changed) {
        impl_->timelines.undo_.push_back({timeline->id, transaction.before, *timeline, "Clip Effects"});
        impl_->timelines.redo_.clear();
        // Give the committed state its own checkpoint, distinct from snapshots
        // captured while the transaction was still transient.
        impl_->documentChanged();
    }
    impl_->effectsTransaction.reset();
    return {changed ? EditStatus::Changed : EditStatus::NoOp, {clipId}, {}};
}

EditResult EditorViewModel::cancelClipEffectsTransaction() {
    if (!hasClipEffectsTransaction()) {
        return {EditStatus::NoOp, {}, {}};
    }
    auto& transaction = *impl_->effectsTransaction;
    auto* timeline = impl_->active();
    auto* clip =
        timeline && timeline->id == transaction.before.id ? timeline->clipById(transaction.clipId) : nullptr;
    if (!clip) {
        return {EditStatus::Invalid, {}, "transaction clip was not found"};
    }
    const std::string clipId = transaction.clipId;
    auto& original = transaction.before.clipById(clipId)->effects;
    const bool changed = clip->effects != original;
    if (changed) {
        clip->effects = std::move(original);
        // Invalidate preview snapshots without changing the document checkpoint.
        ++impl_->revision;
    }
    impl_->effectsTransaction.reset();
    return {changed ? EditStatus::Changed : EditStatus::NoOp, {clipId}, {}};
}

EditResult EditorViewModel::commitTimelineEdit(
    Timeline candidate,
    std::vector<std::string> affectedIds,
    const std::string& name
) {
    Timeline* timeline = impl_->active();
    if (!timeline) {
        return {EditStatus::Invalid, {}, "active timeline is required"};
    }
    std::string error;
    if (!validateTimeline(candidate, &error)) {
        return {EditStatus::Invalid, {}, error};
    }
    if (candidate == *timeline) {
        return {EditStatus::NoOp, std::move(affectedIds), {}};
    }
    const Timeline before = *timeline;
    *timeline = std::move(candidate);
    impl_->timelines.undo_.push_back({timeline->id, before, *timeline, name});
    impl_->timelines.redo_.clear();
    impl_->documentChanged();
    return {EditStatus::Changed, std::move(affectedIds), {}};
}

EditResult EditorViewModel::addTrack(ClipType type) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    const Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    if (type != ClipType::Video && type != ClipType::Audio) {
        return {EditStatus::Unsupported, {}, "only video and audio tracks can be added"};
    }
    Timeline candidate = *timeline;
    const std::string id = addTrackToCandidate(candidate, type);
    return commitTimelineEdit(std::move(candidate), {id}, "Add Track");
}

EditResult EditorViewModel::removeTrack(const std::string& trackId) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    const Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    const Track* track = timeline->trackById(trackId);
    if (!track) {
        return {EditStatus::Invalid, {}, "track was not found"};
    }
    std::vector<std::string> affected{trackId};
    for (const Clip& clip : track->clips) {
        affected.push_back(clip.id);
    }
    Timeline candidate = *timeline;
    candidate.tracks.erase(
        std::remove_if(
            candidate.tracks.begin(), candidate.tracks.end(),
            [&](const Track& value) { return value.id == trackId; }
        ),
        candidate.tracks.end()
    );
    return commitTimelineEdit(std::move(candidate), std::move(affected), "Remove Track");
}

EditResult EditorViewModel::renameTrack(const std::string& trackId, const std::string& name) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    const Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    if (!timeline->trackById(trackId)) {
        return {EditStatus::Invalid, {}, "track was not found"};
    }
    Timeline candidate = *timeline;
    // An empty name restores the default label rather than persisting a blank one.
    candidate.trackById(trackId)->name = name.empty() ? std::nullopt : std::optional<std::string>{name};
    return commitTimelineEdit(std::move(candidate), {trackId}, "Rename Track");
}

EditResult EditorViewModel::reorderTrack(const std::string& trackId, int finalIndex) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    const Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    const auto found =
        std::find_if(timeline->tracks.begin(), timeline->tracks.end(), [&](const Track& value) {
            return value.id == trackId;
        });
    if (found == timeline->tracks.end()) {
        return {EditStatus::Invalid, {}, "track was not found"};
    }
    if (finalIndex < 0 || static_cast<size_t>(finalIndex) >= timeline->tracks.size()) {
        return {EditStatus::Invalid, {}, "track destination index is out of bounds"};
    }
    const size_t sourceIndex = static_cast<size_t>(found - timeline->tracks.begin());
    const size_t destination = static_cast<size_t>(finalIndex);
    if (timeline->tracks[destination].type != found->type) {
        return {EditStatus::Invalid, {}, "track destination must have the same type"};
    }
    Timeline candidate = *timeline;
    // Rotate only matching-type slots. Interleaved other-type tracks retain
    // their exact global positions as well as their relative order.
    Track moved = std::move(candidate.tracks[sourceIndex]);
    size_t hole = sourceIndex;
    if (sourceIndex < destination) {
        for (size_t index = sourceIndex + 1; index <= destination; ++index) {
            if (timeline->tracks[index].type != found->type) {
                continue;
            }
            candidate.tracks[hole] = std::move(candidate.tracks[index]);
            hole = index;
        }
    } else {
        for (size_t index = sourceIndex; index > destination;) {
            --index;
            if (timeline->tracks[index].type != found->type) {
                continue;
            }
            candidate.tracks[hole] = std::move(candidate.tracks[index]);
            hole = index;
        }
    }
    candidate.tracks[destination] = std::move(moved);
    return commitTimelineEdit(std::move(candidate), {trackId}, "Reorder Track");
}

EditResult EditorViewModel::setTrackHidden(const std::string& trackId, bool hidden) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    const Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    if (!timeline->trackById(trackId)) {
        return {EditStatus::Invalid, {}, "track was not found"};
    }
    Timeline candidate = *timeline;
    candidate.trackById(trackId)->hidden = hidden;
    return commitTimelineEdit(std::move(candidate), {trackId}, "Track Visibility");
}

EditResult EditorViewModel::editClipAppearance(const std::string& clipId, const ClipAppearanceEdit& edit) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    auto* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    const auto* current = timeline->clipById(clipId);
    if (!current) {
        return {EditStatus::Invalid, {}, "clip was not found"};
    }
    if (!isVisual(current->mediaType)) {
        return {EditStatus::Unsupported, {}, "appearance requires a video clip"};
    }
    Clip updated;
    std::string error;
    if (!applyClipAppearanceEdit(*current, edit, updated, &error)) {
        return {EditStatus::Invalid, {}, error};
    }
    if (updated == *current) {
        return {EditStatus::NoOp, {clipId}, {}};
    }
    const Timeline before = *timeline;
    *timeline->clipById(clipId) = std::move(updated);
    impl_->timelines.undo_.push_back({timeline->id, before, *timeline, "Clip Appearance"});
    impl_->timelines.redo_.clear();
    impl_->documentChanged();
    return {EditStatus::Changed, {clipId}, {}};
}

EditResult EditorViewModel::beginClipAppearanceTransaction(const std::string& clipId, int64_t localFrame) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    const auto* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    const auto* clip = timeline->clipById(clipId);
    if (!clip) {
        return {EditStatus::Invalid, {}, "clip was not found"};
    }
    if (!isVisual(clip->mediaType)) {
        return {EditStatus::Unsupported, {}, "appearance requires a video clip"};
    }
    impl_->appearanceTransaction = Impl::ClipAppearanceTransaction{clipId, localFrame, *timeline};
    return {EditStatus::Changed, {clipId}, {}};
}

EditResult EditorViewModel::updateClipAppearanceTransaction(const ClipAppearanceEdit& edit) {
    if (!impl_->appearanceTransaction) {
        return {EditStatus::Invalid, {}, "no appearance transaction is pending"};
    }
    auto& transaction = *impl_->appearanceTransaction;
    if (edit.localFrame != transaction.localFrame) {
        return {EditStatus::Invalid, {}, "appearance transaction frame is pinned"};
    }
    auto* timeline = impl_->active();
    auto* clip =
        timeline && timeline->id == transaction.before.id ? timeline->clipById(transaction.clipId) : nullptr;
    if (!clip) {
        return {EditStatus::Invalid, {}, "transaction clip was not found"};
    }
    Clip updated;
    std::string error;
    if (!applyClipAppearanceEdit(*clip, edit, updated, &error)) {
        return {EditStatus::Invalid, {}, error};
    }
    if (edit.property) {
        const auto propertyIndex = static_cast<size_t>(*edit.property);
        if (edit.action != AppearanceEditAction::Values) {
            transaction.explicitKeyActions[propertyIndex] = true;
        }
        // Returning a value gesture to its initial sample must also remove a key
        // implicitly inserted by that gesture, preserving the original raw JSON.
        if (edit.action == AppearanceEditAction::Values && !transaction.explicitKeyActions[propertyIndex]) {
            const auto& original = *transaction.before.clipById(transaction.clipId);
            ClipAppearancePropertyState baseline, current;
            if (inspectClipAppearanceProperty(original, *edit.property, edit.localFrame, baseline) &&
                inspectClipAppearanceProperty(updated, *edit.property, edit.localFrame, current) &&
                baseline.sampled == current.sampled) {
                switch (*edit.property) {
                case AppearanceProperty::Opacity:
                    updated.opacityTrack = original.opacityTrack;
                    break;
                case AppearanceProperty::Position:
                    updated.positionTrack = original.positionTrack;
                    break;
                case AppearanceProperty::Scale:
                    updated.scaleTrack = original.scaleTrack;
                    break;
                case AppearanceProperty::Rotation:
                    updated.rotationTrack = original.rotationTrack;
                    break;
                case AppearanceProperty::Crop:
                    updated.cropTrack = original.cropTrack;
                    break;
                }
            }
        }
    }
    if (updated == *clip) {
        return {EditStatus::NoOp, {transaction.clipId}, {}};
    }
    *clip = std::move(updated);
    ++impl_->revision;
    return {EditStatus::Changed, {transaction.clipId}, {}};
}

EditResult EditorViewModel::commitClipAppearanceTransaction() {
    if (!impl_->appearanceTransaction) {
        return {EditStatus::NoOp, {}, {}};
    }
    const auto& transaction = *impl_->appearanceTransaction;
    const auto* timeline = impl_->active();
    const auto* clip =
        timeline && timeline->id == transaction.before.id ? timeline->clipById(transaction.clipId) : nullptr;
    if (!clip) {
        return {EditStatus::Invalid, {}, "transaction clip was not found"};
    }
    const auto clipId = transaction.clipId;
    const bool changed = *clip != *transaction.before.clipById(clipId);
    if (changed) {
        impl_->timelines.undo_.push_back({timeline->id, transaction.before, *timeline, "Clip Appearance"});
        impl_->timelines.redo_.clear();
        impl_->documentChanged();
    }
    impl_->appearanceTransaction.reset();
    return {changed ? EditStatus::Changed : EditStatus::NoOp, {clipId}, {}};
}

EditResult EditorViewModel::cancelClipAppearanceTransaction() {
    if (!impl_->appearanceTransaction) {
        return {EditStatus::NoOp, {}, {}};
    }
    auto& transaction = *impl_->appearanceTransaction;
    auto* timeline = impl_->active();
    auto* clip =
        timeline && timeline->id == transaction.before.id ? timeline->clipById(transaction.clipId) : nullptr;
    if (!clip) {
        return {EditStatus::Invalid, {}, "transaction clip was not found"};
    }
    const auto clipId = transaction.clipId;
    auto& original = *transaction.before.clipById(clipId);
    const bool changed = *clip != original;
    if (changed) {
        *clip = std::move(original);
        ++impl_->revision;
    }
    impl_->appearanceTransaction.reset();
    return {changed ? EditStatus::Changed : EditStatus::NoOp, {clipId}, {}};
}

EditResult EditorViewModel::setClipAppearance(const std::string& clipId, const ClipAppearancePatch& patch) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    const Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    const Clip* clip = timeline->clipById(clipId);
    if (!clip) {
        return {EditStatus::Invalid, {}, "clip was not found"};
    }
    if (!isVisual(clip->mediaType)) {
        return {EditStatus::Unsupported, {}, "appearance requires a video clip"};
    }
    if (patch.empty()) {
        return {EditStatus::NoOp, {clipId}, {}};
    }

    std::string error;
    if (!validateClipAppearancePatch(*clip, patch, &error)) {
        return {EditStatus::Invalid, {}, error};
    }

    Timeline candidate = *timeline;
    Clip& updated = *candidate.clipById(clipId);
    if (patch.centerX) {
        updated.transform.centerX = *patch.centerX;
    }
    if (patch.centerY) {
        updated.transform.centerY = *patch.centerY;
    }
    if (patch.width) {
        updated.transform.width = *patch.width;
    }
    if (patch.height) {
        updated.transform.height = *patch.height;
    }
    if (patch.rotation) {
        updated.transform.rotation = *patch.rotation;
    }
    if (patch.flipHorizontal) {
        updated.transform.flipHorizontal = *patch.flipHorizontal;
    }
    if (patch.flipVertical) {
        updated.transform.flipVertical = *patch.flipVertical;
    }
    if (patch.cropLeft) {
        updated.crop.left = *patch.cropLeft;
    }
    if (patch.cropTop) {
        updated.crop.top = *patch.cropTop;
    }
    if (patch.cropRight) {
        updated.crop.right = *patch.cropRight;
    }
    if (patch.cropBottom) {
        updated.crop.bottom = *patch.cropBottom;
    }
    if (patch.edgeRounding) {
        updated.edgeRounding = *patch.edgeRounding;
    }
    if (patch.edgeSoftness) {
        updated.edgeSoftness = *patch.edgeSoftness;
    }
    if (patch.opacity) {
        updated.opacity = *patch.opacity;
    }
    if (patch.blendMode) {
        updated.blendMode = *patch.blendMode;
    }
    if (updated == *clip) {
        return {EditStatus::NoOp, {clipId}, {}};
    }

    return commitTimelineEdit(std::move(candidate), {clipId}, "Clip Appearance");
}

EditResult EditorViewModel::setClipOpacity(const std::string& clipId, double opacity) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    const Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    const Clip* clip = timeline->clipById(clipId);
    if (!clip) {
        return {EditStatus::Invalid, {}, "clip was not found"};
    }
    if (!isVisual(clip->mediaType)) {
        return {EditStatus::Unsupported, {}, "opacity requires a video clip"};
    }
    if (!std::isfinite(opacity) || opacity < 0.0 || opacity > 1.0) {
        return {EditStatus::Invalid, {}, "opacity must be finite and between 0 and 1"};
    }
    Timeline candidate = *timeline;
    candidate.clipById(clipId)->opacity = opacity;
    return commitTimelineEdit(std::move(candidate), {clipId}, "Clip Opacity");
}

EditResult EditorViewModel::setTrackMuted(const std::string& trackId, bool muted) {
    if (hasPendingDocumentTransaction()) {
        return {EditStatus::Invalid, {}, "document transaction is pending"};
    }
    Timeline* timeline = impl_->active();
    if (!timeline || compatibilityFor(*timeline).level == CompatibilityLevel::Unsupported) {
        return {EditStatus::Unsupported, {}, "active timeline has an unsupported track or clip layout"};
    }
    const Track* current = timeline->trackById(trackId);
    if (!current) {
        return {EditStatus::Invalid, {}, "track was not found"};
    }
    if (current->muted == muted) {
        return {EditStatus::NoOp, {trackId}, {}};
    }
    Timeline candidate = *timeline;
    candidate.trackById(trackId)->muted = muted;
    std::string error;
    if (!validateTimeline(candidate, &error)) {
        return {EditStatus::Invalid, {}, error};
    }
    const Timeline before = *timeline;
    *timeline = std::move(candidate);
    impl_->timelines.undo_.push_back({timeline->id, before, *timeline, "Track Mute"});
    impl_->timelines.redo_.clear();
    impl_->documentChanged();
    return {EditStatus::Changed, {trackId}, {}};
}

bool EditorViewModel::undo() {
    if (hasPendingDocumentTransaction()) {
        return false;
    }
    if (!impl_->timelines.undo()) {
        return false;
    }
    impl_->documentChanged();
    return true;
}

bool EditorViewModel::redo() {
    if (hasPendingDocumentTransaction()) {
        return false;
    }
    if (!impl_->timelines.redo()) {
        return false;
    }
    impl_->documentChanged();
    return true;
}

bool EditorViewModel::replaceDocument(
    ProjectFile project,
    MediaManifest manifest,
    std::string packageDir,
    std::string* error
) {
    if (hasPendingDocumentTransaction()) {
        setError(error, "document transaction is pending");
        return false;
    }
    if (!validateProject(project, error) || !manifest.validate(error)) {
        return false;
    }
    impl_->timelines.replace(std::move(project));
    impl_->manifest = std::move(manifest);
    impl_->packageDir = std::move(packageDir);
    impl_->documentChanged();
    return true;
}

void EditorViewModel::setProjectDir(std::string root) {
    impl_->packageDir = std::move(root);
}

} // namespace heisenberg
