#include "IPerformance.hpp"
#include <cstdio>
#include <string_view>

#ifdef HB_PERFORMANCE_ENABLED
#include "CpuPerformance.hpp"
#include "GpuPerformance.hpp"
#include "MemoryPerformance.hpp"
#include "VideoMemoryPerformance.hpp"
#include "TracyContext.hpp"
#include <atomic>
#include <condition_variable>
#include <thread>
#endif

namespace Performance {
#ifdef HB_PERFORMANCE_ENABLED
namespace {
class DefaultPerformance final : public IPerformance {
    void sample(std::stop_token stop) {
        cpu.thread("Performance.Memory");
        std::condition_variable_any wake;
        std::mutex mutex;
        std::unique_lock lock(mutex);
        while (!stop.stop_requested() && context.isConnected()) {
            memory.sample();
            video.sample();
            wake.wait_for(lock, stop, std::chrono::milliseconds(500), [] { return false; });
        }
    }

public:
    ~DefaultPerformance() override { shutdown(); }
    bool initialize(const Options& options) override {
        if (!context.start(options)) return false;
        sampler = std::jthread([this](std::stop_token stop) { sample(stop); });
        return true;
    }
    bool isActive() const noexcept override { return sampler.joinable(); }
    bool isConnected() const noexcept override { return context.isConnected(); }
    bool shutdown() noexcept override {
        if (sampler.joinable()) {
            sampler.request_stop();
            sampler.join();
            video.bind(nullptr);
        }
        return context.shutdown();
    }
    void begin(Zone& z, Site& s) override { cpu.begin(z, s); }
    void thread(const char* name) override { cpu.thread(name); }
    void frame() override { cpu.frame(); }
    void message(const char* text) override { context.message(text); }
    void plot(const char* name, double value) override { context.plot(name, value); }
    void allocate(const void* p, size_t bytes, const char* pool) override { memory.allocate(p, bytes, pool); }
    void release(const void* p, const char* pool) override { memory.release(p, pool); }
    bool monitorAdapter(const uint8_t* id) override { return video.bind(id); }
    std::unique_ptr<IGpuPerformance> createGpuPerformance(const GpuPerformanceConfig& cfg) override {
        return makeGpuPerformance(context, cfg);
    }

private:
    TracyContext context;
    CpuPerformance cpu{context};
    MemoryPerformance memory{context};
    VideoMemoryPerformance video{context};
    std::jthread sampler;
};

std::mutex lifecycle;
std::atomic<std::shared_ptr<IPerformance>> current;
}

std::shared_ptr<IPerformance> detail::acquire() noexcept {
    return current.load(std::memory_order_acquire);
}

bool registerInstance(std::unique_ptr<IPerformance> instance, const Options& options) {
    std::lock_guard lock(lifecycle);
    if (!instance) {
        std::fprintf(stderr, "Performance: cannot register an empty instance\n");
        return false;
    }
    if (detail::acquire()) {
        std::fprintf(stderr, "Performance: session already registered\n");
        return false;
    }
    std::shared_ptr<IPerformance> owner(std::move(instance));
    try {
        if (owner->initialize(options) && owner->isActive()) {
            current.store(std::move(owner), std::memory_order_release);
            return true;
        }
    } catch (...) {
        owner->shutdown();
        throw;
    }
    owner->shutdown();
    return false;
}

bool shutdown() noexcept {
    std::lock_guard lock(lifecycle);
    auto owner = current.exchange(nullptr);
    if (!owner) return true;
    // Scopes and GPU handles pin the session. Never tear down an SDK under a live zone.
    if (owner.use_count() != 1) {
        current.store(std::move(owner));
        std::fprintf(stderr, "Performance: session still in use, release scopes and GPU handles before shutdown\n");
        return false;
    }
    return owner->shutdown();
}
#else
std::shared_ptr<IPerformance> detail::acquire() noexcept { return {}; }
bool registerInstance(std::unique_ptr<IPerformance>, const Options&) { return false; }
bool shutdown() noexcept { return true; }
#endif

bool active() noexcept { return bool(detail::acquire()); }

bool isConnected() noexcept {
    auto owner = detail::acquire();
    return owner && owner->isConnected();
}

bool initialize(int argc, char** argv, const Options& options) {
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) != "--PerformanceAnalyze") continue;
#ifdef HB_PERFORMANCE_ENABLED
        return registerInstance(std::make_unique<DefaultPerformance>(), options);
#else
        std::fprintf(stderr, "Performance: this build has profiling disabled\n");
        return false;
#endif
    }
    return !active();
}
}
