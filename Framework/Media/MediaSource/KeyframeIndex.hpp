#pragma once

#include "PacketReader.hpp"

namespace heisenberg::media_source {

struct KeyframeIndex {
    std::optional<MediaTime> before, earlier, next;
    bool covered = false;
    static KeyframeIndex query(const PacketReader&, const Stream&, MediaTime);
};

} // namespace heisenberg::media_source
