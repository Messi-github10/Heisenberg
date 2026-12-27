#pragma once

#include "IMediaSource.hpp"

#include <list>
#include <chrono>

namespace heisenberg::media_source {

class SessionLease {
    friend class DecoderSessionPool;
    std::shared_ptr<IMediaSource> source_;

  public:
    SessionLease() = default;
    SessionLease(SessionLease&&) = default;
    SessionLease& operator=(SessionLease&&) = default;

    IMediaSource* operator->() const {
        return source_.get();
    }

    explicit operator bool() const {
        return !!source_;
    }
};

// Pool access is serialized on the executor owner. A worker only sees its
// lease. Removing an entry drops ownership after its last lease returns.
class DecoderSessionPool {
  public:
    MediaResult<SessionLease> borrow(const SourceConfig&, const Context&, std::optional<MediaTime> = {});
    void releasePictures();
    void retain(const std::vector<SourceConfig>& compatible);
    Statistics statistics() const;
    size_t capacity = 8;

  private:
    struct Entry {
        SourceConfig config;
        std::shared_ptr<IMediaSource> source;
        std::chrono::steady_clock::time_point used = std::chrono::steady_clock::now();
    };

    struct Unavailable {
        SourceConfig config;
        MediaResult<SourceInfo> result;
    };

    std::list<Unavailable> unavailable_;
    std::list<Entry> entries_;
    Statistics retired_;
};

} // namespace heisenberg::media_source
