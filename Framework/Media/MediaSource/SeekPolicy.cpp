#include "SeekPolicy.hpp"

#include <algorithm>

namespace heisenberg::media_source {

SeekDecision planSeek(
    MediaTime target,
    std::optional<MediaTime> cursor,
    bool seekable,
    std::optional<MediaTime> keyframe,
    Rational rate,
    unsigned pipelineFrames
) {
    SeekDecision decision{SeekAction::Advance, SeekReason::Sequential, target, keyframe};
    const auto progress = cursor ? cursor->seconds() : 0.0;
    const double fps = rate.toDouble();
    const double refill = pipelineFrames / (fps > 0 ? fps : 24.0);
    // Compare in source seconds. Without a trustworthy GOP boundary, charge
    // an additional second for a possible backward landing.
    decision.advanceSeconds = std::max(0.0, target.seconds() - progress);
    decision.jumpSeconds = refill + (keyframe ? std::max(0.0, target.seconds() - keyframe->seconds()) : 1.0);
    if (cursor && target < *cursor) {
        decision.action = seekable ? SeekAction::Seek : SeekAction::Unreachable;
        decision.reason = seekable ? SeekReason::PastCursor : SeekReason::LiveHistory;
    } else if (seekable && decision.advanceSeconds > decision.jumpSeconds) {
        decision.action = SeekAction::Seek;
        decision.reason = keyframe ? SeekReason::IndexedJump : SeekReason::UnindexedJump;
    }
    decision.allowSkip = decision.action == SeekAction::Seek && keyframe && fps > 0 &&
                         (target.seconds() - keyframe->seconds()) * fps > 18;
    return decision;
}

SeekAction chooseSeek(
    MediaTime target,
    std::optional<MediaTime> cursor,
    bool seekable,
    std::optional<MediaTime> keyframe
) {
    return planSeek(target, cursor, seekable, keyframe, {24, 1}, 6).action;
}

} // namespace heisenberg::media_source
