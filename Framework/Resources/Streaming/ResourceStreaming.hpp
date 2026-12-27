#pragma once

#include "ResidencyCache.hpp"

#include <Resources/Pool/ResourcePool.hpp>

#include <list>

namespace heisenberg::resource::gpu {

class ResourceStreaming {
  public:
    explicit ResourceStreaming(IResourceBackend&, BudgetPolicy = {});
    uint64_t request(StreamingRequest);
    bool cancel(uint64_t ticket);
    // Nonblocking poll of provider futures and GPU completions on the render thread.
    void pump(BudgetAdvice advice = {}, size_t maxUploads = 2);
    uint64_t reclaim(ResourcePool&, BudgetAdvice);

    uint64_t evictable() const {
        return cache_.evictable();
    }

    size_t pending() const {
        return jobs_.size();
    }

    void close();

  private:
    struct Client {
        uint64_t ticket;
        std::stop_token stop;
        std::function<void(StreamResult)> notify;
        bool cancelled = false;
    };

    struct Job {
        ContentKey key;
        hw::TextureDescriptor desc;
        std::function<PixelFuture()> provide;
        int64_t priority, neededAt;
        bool prefetch, rebuildable;
        std::vector<Client> clients;
        PixelFuture pixels;
        hw::Texture texture;
        hw::Completion uploaded;
    };

    void upload(Job&, std::shared_ptr<const hw::Bytes>);
    void flush();
    IResourceBackend& api_;
    ResidencyCache cache_;
    BudgetPolicy policy_;
    std::map<Asset, uint64_t> versions_;
    std::list<Job> jobs_;
    std::list<PixelFuture> abandoned_;
    uint64_t ticket_ = 0;
    bool closing_ = false;
};

} // namespace heisenberg::resource::gpu
