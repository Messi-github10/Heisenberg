#pragma once

#include <Models/ClipAppearance.hpp>
#include <Models/MediaManifest.hpp>
#include <Models/MediaResolver.hpp>

#include "EditorViewModelTimelines.hpp"

#include <Models/TimelineSettings.hpp>

#include <functional>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace heisenberg {

enum class EditStatus { Changed, NoOp, Unsupported, Invalid };

struct EditResult {
    EditStatus status = EditStatus::NoOp;
    std::vector<std::string> affectedIds;
    std::string message;

    bool changed() const {
        return status == EditStatus::Changed;
    }
};

enum class TrimEdge { Left, Right };

struct ClipMoveRequest {
    std::string clipId;
    std::string targetTrackId;
    int64_t startFrame = 0;
};

class EditorViewModel {
  public:
    EditorViewModel();
    ~EditorViewModel();
    EditorViewModel(const EditorViewModel&) = delete;
    EditorViewModel& operator=(const EditorViewModel&) = delete;

    void setHardwareDecode(bool enabled);
    void setProfile(TimelineSettings settings);
    EditResult applyTimelineSettings(const TimelineSettings& settings);
    const EditorViewModelTimelines& timelines() const;
    uint64_t revision() const;
    bool importMedia(const std::string& path, std::string* error = nullptr);

    EditResult addTextClip(std::string text, bool subtitle, int64_t startFrame, int64_t durationFrames,
                           JsonValue style = JsonValue::object());
    EditResult editTextClip(const std::string& id, std::string text, JsonValue style);
    EditResult setPlayback(const std::string& id, double speed, bool reverse, bool blendFrames);
    EditResult placeClip(
        const std::string& mediaRef,
        int64_t startFrame,
        int64_t durationFrames = -1,
        int64_t trimStartFrame = 0,
        const std::string& targetTrackId = {},
        bool createNewTrack = false
    );
    EditResult insertClip(
        const std::string& mediaRef,
        int64_t startFrame,
        int64_t durationFrames = -1,
        int64_t trimStartFrame = 0,
        const std::string& targetTrackId = {},
        bool createNewTrack = false
    );
    EditResult rippleDeleteClip(const std::string& clipId);
    EditResult
    setClipAudio(const std::string& clipId, double volume, int64_t fadeInFrames, int64_t fadeOutFrames);
    EditResult addTrack(ClipType type);
    EditResult removeTrack(const std::string& trackId);
    EditResult renameTrack(const std::string& trackId, const std::string& name);
    // finalIndex is a global Timeline::tracks index of the same type. Reorder
    // only same-type slots, preserving other-type positions; order is top-first.
    EditResult reorderTrack(const std::string& trackId, int finalIndex);
    EditResult setTrackHidden(const std::string& trackId, bool hidden);
    EditResult setClipAppearance(const std::string& clipId, const ClipAppearancePatch& patch);
    EditResult editClipAppearance(const std::string& clipId, const ClipAppearanceEdit& edit);
    EditResult beginClipAppearanceTransaction(const std::string& clipId, int64_t localFrame);
    EditResult updateClipAppearanceTransaction(const ClipAppearanceEdit& edit);
    EditResult commitClipAppearanceTransaction();
    EditResult cancelClipAppearanceTransaction();
    bool hasPendingDocumentTransaction() const;
    EditResult setClipOpacity(const std::string& clipId, double opacity);
    EditResult setTrackMuted(const std::string& trackId, bool muted);
    EditResult setColorSettings(const ColorSettings& settings);
    EditResult setMediaInputColorSpace(const std::string& mediaRef, const std::string& space);
    EditResult setClipEffects(const std::string& clipId, std::optional<JsonValue> effects);
    // Preview opaque effects without history. Commit records one net edit; cancel
    // restores the exact original payload. Other document mutations are blocked.
    EditResult beginClipEffectsTransaction(const std::string& clipId);
    EditResult updateClipEffectsTransaction(std::optional<JsonValue> effects);
    EditResult commitClipEffectsTransaction();
    EditResult cancelClipEffectsTransaction();
    EditResult moveClip(
        const std::string& clipId,
        int64_t startFrame,
        const std::string& targetTrackId = {},
        bool createNewTrack = false
    );
    // Atomically overwrite destination intervals; empty targets retain source tracks.
    // A new track requires video clips from one source and all empty targets.
    EditResult moveClips(const std::vector<ClipMoveRequest>& moves, bool createNewTrack = false);
    EditResult splitClip(const std::string& clipId, int64_t atFrame);
    EditResult trimClip(const std::string& clipId, TrimEdge edge, int64_t deltaFrames);
    EditResult removeClips(const std::vector<std::string>& clipIds);

    bool undo();
    bool redo();

    bool replaceDocument(
        ProjectFile project,
        MediaManifest manifest,
        std::string packageDir = {},
        std::string* error = nullptr
    );

    const ProjectFile& project() const;
    const MediaManifest& manifest() const;
    MediaResolver resolver() const;
    const Timeline* activeTimeline() const;
    const Track* activeTrack() const;
    std::vector<MediaAsset> assets() const;
    const std::string& projectDir() const;
    ProjectCompatibility compatibility() const;

  private:
    friend class VideoProject;
    // Rendering revisions include previews; this checkpoint changes only for
    // committed edits and keeps cancellation from dirtying a saved document.
    uint64_t documentRevision() const;
    bool hasClipEffectsTransaction() const;
    void setProjectDir(std::string root);
    EditResult placeClipInternal(
        const std::string& mediaRef,
        int64_t startFrame,
        int64_t durationFrames,
        int64_t trimStartFrame,
        const std::string& targetTrackId,
        bool insert,
        bool createNewTrack
    );
    EditResult
    commitTimelineEdit(Timeline candidate, std::vector<std::string> affectedIds, const std::string& name);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace heisenberg
