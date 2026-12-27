#pragma once

#include "VideoFrameCache.hpp"

#include <deque>

#include <Media/Decoder/DecoderContext.hpp>

namespace heisenberg::media_source {

struct VideoDecodeState {
    decoder::DecoderContext decoder;

    struct Buffered {
        std::shared_ptr<VideoFrame> frame;
        size_t bytes;
    };

    Reservation<Resource::VideoBytes> bufferedBytes;
    std::deque<Buffered> buffered;
    VideoSample current;
    std::shared_ptr<VideoFrame> published;
    std::shared_ptr<VideoFrame> next;
    VideoFrameCache history;
    std::optional<MediaTime> delivered;
    bool draining = false, drained = false;
    bool hardware = false;
    bool openGop = false, verifyLanding = false, unsafeLanding = false;
    std::optional<int64_t> skipBefore;
    int64_t frameTicks = 0;

    void flush() {
        skipBefore.reset();
        decoder.flush();
        history.discontinuity();
        buffered.clear();
        bufferedBytes.clear();
        current = {};
        published.reset();
        next.reset();
        draining = drained = false;
        verifyLanding = unsafeLanding = false;
    }
};

} // namespace heisenberg::media_source
