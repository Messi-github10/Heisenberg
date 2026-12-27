#pragma once

#include "MediaSourceTypes.hpp"

namespace heisenberg::media_source {

enum class SeekAction { Advance, Seek, Unreachable };
enum class SeekReason { Sequential, PastCursor, LiveHistory, IndexedJump, UnindexedJump };

struct SeekDecision {
    SeekAction action = SeekAction::Advance;
    SeekReason reason = SeekReason::Sequential;
    MediaTime target;
    std::optional<MediaTime> anchor;
    double advanceSeconds = 0, jumpSeconds = 0;
    bool allowSkip = false;
};

SeekDecision planSeek(
    MediaTime target,
    std::optional<MediaTime> cursor,
    bool seekable,
    std::optional<MediaTime> keyframe,
    Rational rate,
    unsigned pipelineFrames
);

SeekAction chooseSeek(
    MediaTime target,
    std::optional<MediaTime> cursor,
    bool seekable,
    std::optional<MediaTime> keyframe
);

} // namespace heisenberg::media_source
