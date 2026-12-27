#pragma once

#include "AudioSampleCache.hpp"

#include <Media/Process/AudioResampler.hpp>
#include <Media/Decoder/DecoderContext.hpp>

namespace heisenberg::media_source {

struct AudioDecodeState {
    decoder::DecoderContext decoder;
    AudioResampler resampler;
    AudioSampleCache cache;
    std::optional<int64_t> expectedInput;
    std::optional<int64_t> delivered;
    AudioSpec output;
    std::optional<int64_t> phaseAnchor;
    std::optional<int64_t> knownEnd;

    bool needs(int64_t end) const {
        return !drained && cache.until < end && (!knownEnd || cache.until < *knownEnd);
    }

    bool drained = false;
};

} // namespace heisenberg::media_source
