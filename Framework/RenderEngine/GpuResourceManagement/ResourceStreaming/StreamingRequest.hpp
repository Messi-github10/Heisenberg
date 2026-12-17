#pragma once
#include "../MemoryBudget/BudgetPolicy.hpp"
#include "../ResourcePool/TexturePool.hpp"
#include <string>
#include <stop_token>
#include <future>
#include <functional>

namespace heisenberg::GpuResourceManagement {

enum class Content { VideoFrame, Image, Lut };
struct Asset {
    Content type;
    std::string name; // Include frame identity for video.
    auto operator<=>(const Asset&) const = default;
};
struct ContentKey {
    Asset asset;
    uint64_t version;
    auto operator<=>(const ContentKey&) const = default;
};
struct Resident {
    ContentKey key;
    hw::Texture texture;
    hw::TextureDescriptor descriptor;
    uint64_t bytes;
};
using Pin = std::shared_ptr<const Resident>;
using PixelFuture = std::shared_future<std::shared_ptr<const hw::Bytes>>;
enum class StreamStatus { Ready, Cancelled, Superseded, Failed };
struct StreamResult {
    StreamStatus status;
    Pin resident;
    std::exception_ptr error;
};
struct StreamingRequest {
    ContentKey key;
    hw::TextureDescriptor descriptor;
    std::function<PixelFuture()> provide;
    std::function<void(StreamResult)> notify;
    std::stop_token stop;
    int64_t neededAt = 0;
    int priority = 0;
    Workload workload = Workload::Preview;
    bool prefetch = false;
    bool rebuildable = true;
};

} // namespace heisenberg::GpuResourceManagement
