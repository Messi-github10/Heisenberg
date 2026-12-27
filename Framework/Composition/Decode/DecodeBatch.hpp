#pragma once

#include <Media/MediaSource/MediaSourceTypes.hpp>

namespace heisenberg {

// Each unique source read has exactly one writer. Layer order is carried by
// the owner separately and does not depend on worker completion order.
struct DecodeRequest {
    media_source::SourceConfig config;
    media_source::MediaTime time;
    double tolerance = 0, earliest = 0;
    media_source::MediaResult<media_source::VideoSample> result;
    uint64_t queueNs = 0, sourceNs = 0;
};

using DecodeBatch = std::vector<DecodeRequest>;
} // namespace heisenberg
