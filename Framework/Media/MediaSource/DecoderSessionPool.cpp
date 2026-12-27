#include "DecoderSessionPool.hpp"
#include "MediaSourceFactory.hpp"
#include "AudioStreamState.hpp"

#include <algorithm>
#include <cmath>
#include <cerrno>

namespace heisenberg::media_source {

MediaResult<SessionLease> DecoderSessionPool::borrow(
    const SourceConfig& config,
    const Context& context,
    std::optional<MediaTime> target
) {
    if (context.stopped()) {
        return {Status::Cancelled};
    }
    for (const auto& failed : unavailable_) {
        if (failed.config != config) {
            continue;
        }
        const auto& error = failed.result;
        return {error.status, {}, error.error, error.reason, error.code};
    }
    const auto now = std::chrono::steady_clock::now();
    for (auto it = entries_.begin(); it != entries_.end();) {
        const bool expired = now - it->used > std::chrono::seconds(60);
        const bool stale =
            it->config.hardware && config.hardware && it->config.deviceGeneration != config.deviceGeneration;
        if ((expired || stale) && it->source.use_count() == 1 && it->source->info().seekable) {
            retired_ += it->source->statistics();
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }
    auto best = entries_.end();
    double distance = 0;
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        const bool videoCompatible =
            target && !it->source->info().sharedInput && sameVideoInput(it->config, config);
        if (!videoCompatible && it->config != config) {
            if (it->config.path == config.path && !it->source->info().seekable) {
                return {
                    Status::Failure,
                    {},
                    "Cannot reopen a live input for a different stream",
                    Reason::Unreachable
                };
            }
            continue;
        }
        if (it->source.use_count() != 1) {
            if (!it->source->info().seekable) {
                return {Status::Failure, {}, "Live input busy", Reason::Resource};
            }
            continue;
        }
        double cost = 0;
        if (target && !it->source->covers(*target)) {
            const auto cursor = it->source->state().frontier;
            const auto delta = target->seconds() - (cursor ? cursor->seconds() : 0.0);
            // Cache, forward progress, then rewind with a pipeline refill.
            cost = 1.0 + std::abs(delta) + (delta < 0 ? 0.25 : 0.0);
        }
        if (best == entries_.end() || cost < distance) {
            best = it;
            distance = cost;
        }
    }
    if (best == entries_.end()) {
        auto evictIdle = [&] {
            auto idle = std::find_if(entries_.rbegin(), entries_.rend(), [](const Entry& e) {
                return e.source.use_count() == 1 && e.source->info().seekable;
            });
            if (idle == entries_.rend()) {
                return false;
            }
            retired_ += idle->source->statistics();
            entries_.erase(std::prev(idle.base()));
            return true;
        };
        while (entries_.size() >= capacity) {
            if (!evictIdle()) {
                return {Status::Failure, {}, "No idle decoder slot", Reason::Resource};
            }
        }
        auto source = createMediaSource();
        auto result = source->open(config, context);
        // Other executors can exhaust the process budget before this pool
        // reaches its own limit. Only retry while we can free local capacity.
        while (!result && result.reason == Reason::Resource && !context.stopped() && evictIdle()) {
            retired_ += source->statistics();
            result = source->open(config, context);
        }
        if (!result) {
            retired_ += source->statistics();
            // Suppress deterministic failures within this plan/version. Never
            // latch cancellations, intermittent I/O or resource pressure.
            if (result.status == Status::Failure &&
                (result.reason == Reason::MissingStream || result.code == AVERROR(ENOENT))) {
                unavailable_.push_front({config, result});
                if (unavailable_.size() > 64) {
                    unavailable_.pop_back();
                }
            }
            return {result.status, {}, result.error, result.reason, result.code};
        }
        entries_.push_front({config, std::move(source)});
    } else {
        best->used = now;
        entries_.splice(entries_.begin(), entries_, best);
    }
    MediaResult<SessionLease> result;
    result.value.source_ = entries_.front().source;
    return result;
}

void DecoderSessionPool::retain(const std::vector<SourceConfig>& compatible) {
    unavailable_.clear();
    for (auto it = entries_.begin(); it != entries_.end();) {
        const auto& key = it->config;
        if (key.version && (!key.fileVersion || key.fileVersion == localVersion(key.path)) &&
            std::any_of(compatible.begin(), compatible.end(), [&](const auto& candidate) {
                return candidate == it->config ||
                       (!it->source->info().sharedInput && sameVideoInput(it->config, candidate));
            })) {
            ++it;
            continue;
        }
        if (it->source.use_count() == 1) {
            retired_ += it->source->statistics();
        }
        it = entries_.erase(it);
    }
    while (entries_.size() > capacity) {
        if (entries_.back().source.use_count() == 1) {
            retired_ += entries_.back().source->statistics();
        }
        entries_.pop_back();
    }
}

void DecoderSessionPool::releasePictures() {
    for (auto& entry : entries_) {
        if (entry.source.use_count() == 1) {
            entry.source->releasePicture();
        }
    }
}

Statistics DecoderSessionPool::statistics() const {
    auto stats = retired_;
    for (auto& entry : entries_) {
        stats += entry.source->statistics();
    }
    return stats;
}

} // namespace heisenberg::media_source
