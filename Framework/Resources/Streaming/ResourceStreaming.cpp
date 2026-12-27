#include "ResourceStreaming.hpp"

#include <algorithm>
#include <chrono>

namespace heisenberg::resource::gpu {

ResourceStreaming::ResourceStreaming(IResourceBackend& api, BudgetPolicy policy)
    : api_(api), cache_(api), policy_(policy) {}

uint64_t ResourceStreaming::request(StreamingRequest r) {
    if (closing_ || !r.provide || !r.notify || r.key.asset.name.empty() || r.descriptor.levels != 1) {
        throw std::invalid_argument("Invalid streaming request");
    }
    r.descriptor.usage = r.descriptor.usage | hw::Usage::CopyDst;
    TexturePool::bytes(r.descriptor);
    int64_t priority = int64_t(r.priority) +
                       (r.workload == Workload::Preview ? policy_.previewPriority : policy_.exportPriority);
    auto& version = versions_[r.key.asset];
    if (r.key.version > version) {
        version = r.key.version;
        cache_.supersede(r.key);
    }
    auto it = std::ranges::find(jobs_, r.key, &Job::key);
    if (it == jobs_.end()) {
        jobs_.push_back(
            {r.key, r.descriptor, std::move(r.provide), priority, r.neededAt, r.prefetch, r.rebuildable}
        );
        it = std::prev(jobs_.end());
    } else {
        if (!TexturePool::compatible(it->desc, r.descriptor)) {
            throw std::invalid_argument("Conflicting descriptors for the same content version");
        }
        it->priority = std::max(it->priority, priority);
        it->neededAt = std::min(it->neededAt, r.neededAt);
        it->prefetch &= r.prefetch;
        it->rebuildable &= r.rebuildable;
    }
    it->clients.push_back({++ticket_, r.stop, std::move(r.notify)});
    return ticket_;
}

bool ResourceStreaming::cancel(uint64_t ticket) {
    for (auto& job : jobs_) {
        auto it = std::ranges::find(job.clients, ticket, &Client::ticket);
        if (it != job.clients.end() && !it->cancelled) {
            it->cancelled = true;
            return true;
        }
    }
    return false;
}

void ResourceStreaming::upload(Job& job, std::shared_ptr<const hw::Bytes> data) {
    const auto bytes = TexturePool::bytes(job.desc);
    if (!data || data->size() != bytes) {
        throw std::invalid_argument("Unexpected pixel count");
    }
    auto result = api_.uploadTexture(job.desc, job.key.asset.name, std::move(data));
    job.uploaded = std::move(result.completion);
    job.texture = result.texture;
}

void ResourceStreaming::flush() {
    if (!api_.idle()) {
        api_.submit();
    }
}

void ResourceStreaming::pump(BudgetAdvice advice, size_t maxUploads) {
    if (!api_.idle()) {
        throw std::logic_error("Pump streaming between render batches");
    }
    // The final reference to a std::async future may block on destruction.
    // Keep cancelled providers alive until their work has actually finished.
    abandoned_.remove_if([](const PixelFuture& future) {
        return future.wait_for(std::chrono::seconds(0)) != std::future_status::timeout;
    });
    jobs_.sort([](const Job& a, const Job& b) {
        if (a.prefetch != b.prefetch) {
            return !a.prefetch;
        }
        if (a.priority != b.priority) {
            return a.priority > b.priority;
        }
        return a.neededAt < b.neededAt;
    });
    std::vector<std::pair<std::function<void(StreamResult)>, StreamResult>> notifications;
    size_t starts = maxUploads;
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        auto& j = *it;
        bool stale = versions_.at(j.key.asset) != j.key.version;
        std::erase_if(j.clients, [&](Client& client) {
            bool cancelled = closing_ || client.cancelled || client.stop.stop_requested();
            if (!stale && !cancelled) {
                return false;
            }
            StreamResult result{cancelled ? StreamStatus::Cancelled : StreamStatus::Superseded};
            notifications.emplace_back(std::move(client.notify), result);
            return true;
        });
        if (j.clients.empty() && j.pixels.valid()) {
            abandoned_.push_back(std::move(j.pixels));
        }
        StreamResult result{StreamStatus::Ready};
        try {
            if (j.texture) {
                if (!j.uploaded.ready()) {
                    ++it;
                    continue;
                }
                j.uploaded.wait();
                if (j.clients.empty()) {
                    api_.destroy(j.texture.id());
                    flush();
                } else {
                    result.resident = cache_.insert(
                        {j.key, j.texture, j.desc, TexturePool::bytes(j.desc)}, j.priority, j.rebuildable
                    );
                }
            } else if (!j.clients.empty()) {
                result.resident = cache_.find(j.key, j.priority, j.rebuildable);
                if (result.resident && !TexturePool::compatible(result.resident->descriptor, j.desc)) {
                    throw std::invalid_argument("Inconsistent cached texture descriptor");
                }
                if (!result.resident) {
                    if (!maxUploads || (j.prefetch && !advice.allowPrefetch)) {
                        ++it;
                        continue;
                    }
                    if (!j.pixels.valid()) {
                        if (!starts) {
                            ++it;
                            continue;
                        }
                        --starts;
                        j.pixels = j.provide();
                        if (!j.pixels.valid()) {
                            throw std::runtime_error("Missing provider future");
                        }
                    }
                    auto state = j.pixels.wait_for(std::chrono::seconds(0));
                    if (state == std::future_status::deferred) {
                        throw std::invalid_argument("Streaming requires an asynchronous provider");
                    }
                    if (state == std::future_status::ready) {
                        upload(j, j.pixels.get());
                        j.pixels = {};
                        j.provide = {};
                        --maxUploads;
                    }
                    ++it;
                    continue;
                }
            }
        } catch (...) {
            result = {StreamStatus::Failed, {}, std::current_exception()};
        }
        for (auto& client : j.clients) {
            notifications.emplace_back(std::move(client.notify), result);
        }
        it = jobs_.erase(it);
    }
    cache_.evict(advice.evictCache);
    flush();
    std::exception_ptr error;
    for (auto& [notify, result] : notifications) {
        try {
            notify(std::move(result));
        } catch (...) {
            if (!error) {
                error = std::current_exception();
            }
        }
    }
    if (error) {
        std::rethrow_exception(error);
    }
}

uint64_t ResourceStreaming::reclaim(ResourcePool& pool, BudgetAdvice advice) {
    if (!api_.idle()) {
        throw std::logic_error("Reclaim between render batches");
    }
    auto freed = pool.trim(advice.trimPool);
    flush();
    freed += cache_.evict(advice.evictCache);
    flush();
    return freed;
}

void ResourceStreaming::close() {
    closing_ = true;
    for (auto& j : jobs_) {
        if (j.texture) {
            j.uploaded.done.wait();
        }
    }
    pump({}, 0);
    while (cache_.evict(UINT64_MAX, true)) {
        flush();
    }
    if (cache_.size()) {
        throw std::logic_error("Release resident pins before closing");
    }
}

} // namespace heisenberg::resource::gpu
