#include "KeyframeIndex.hpp"

namespace heisenberg::media_source {

KeyframeIndex KeyframeIndex::query(const PacketReader& reader, const Stream& stream, MediaTime target) {
    const auto base = stream.codec.timeBase;
    const auto ticks =
        av_rescale_q_rnd(target.ticks, target.base.toAVRational(), base.toAVRational(), AV_ROUND_DOWN);
    const auto window = reader.input.keyframes(stream.index, ticks);
    KeyframeIndex result;
    result.covered = window.covered;
    if (window.before && *window.before <= ticks) {
        result.before = MediaTime{*window.before, base};
    }
    if (result.before && window.earlier && *window.earlier < *window.before) {
        result.earlier = MediaTime{*window.earlier, base};
    }
    if (window.next && *window.next > ticks) {
        result.next = MediaTime{*window.next, base};
    }
    return result;
}

} // namespace heisenberg::media_source
