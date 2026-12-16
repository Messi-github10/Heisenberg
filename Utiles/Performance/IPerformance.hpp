#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <utility>

namespace Performance {
struct Options {
    std::filesystem::path output;
    std::filesystem::path capture;
    unsigned timeoutMs = 10000;
};

struct Site {
    const char* name;
    const char* function;
    const char* file;
    uint32_t line;
    std::once_flag once{};
    alignas(std::max_align_t) std::byte descriptor[48]{};
};

class Zone {
public:
    Zone() = default;
    Zone(const Zone&) = delete;
    Zone& operator=(const Zone&) = delete;
    ~Zone() { if (destroy) destroy(storage); }

    template<class T, class... Args>
    void emplace(Args&&... args) {
        static_assert(sizeof(T) <= sizeof(storage) && alignof(T) <= alignof(std::max_align_t));
        std::construct_at(reinterpret_cast<T*>(storage), std::forward<Args>(args)...);
        destroy = [](void* p) { std::destroy_at(static_cast<T*>(p)); };
    }
private:
    alignas(std::max_align_t) std::byte storage[64];
    void (*destroy)(void*) = nullptr;
};

struct GpuPerformanceConfig;
class IGpuPerformance;
class IPerformance {
public:
    virtual ~IPerformance() = default;
    virtual bool initialize(const Options&) = 0;
    virtual bool shutdown() noexcept = 0;
    virtual bool isActive() const noexcept = 0;
    virtual bool isConnected() const noexcept = 0;

    virtual void begin(Zone&, Site&) = 0;
    virtual void thread(const char*) = 0;
    virtual void frame() = 0;
    virtual void message(const char*) = 0;
    virtual void plot(const char*, double) = 0;
    virtual void allocate(const void*, size_t, const char* pool) = 0;
    virtual void release(const void*, const char* pool) = 0;
    virtual bool monitorAdapter(const uint8_t* luid) = 0;
    virtual std::unique_ptr<IGpuPerformance> createGpuPerformance(const GpuPerformanceConfig&) = 0;
};

bool registerInstance(std::unique_ptr<IPerformance>, const Options& = {});
bool initialize(int argc, char** argv, const Options& = {});
bool active() noexcept;
bool isConnected() noexcept;
bool shutdown() noexcept;

namespace detail {
std::shared_ptr<IPerformance> acquire() noexcept;
class CpuScope {
public:
    explicit CpuScope(Site& site) { if (owner) owner->begin(zone, site); }

private:
    std::shared_ptr<IPerformance> owner = acquire();
    Zone zone;
};
}
}

#ifdef HB_PERFORMANCE_ENABLED
#define HB_PERF_JOIN_IMPL(a,b) a##b
#define HB_PERF_JOIN(a,b) HB_PERF_JOIN_IMPL(a,b)
#define HB_PERF_SITE(label) \
    static constinit ::Performance::Site HB_PERF_JOIN(hbPerfSite_,__LINE__) \
        {label, __FUNCTION__, __FILE__, __LINE__}
#define PERF_SCOPE(label) \
    HB_PERF_SITE(label); \
    ::Performance::detail::CpuScope HB_PERF_JOIN(hbPerfScope_,__LINE__)(HB_PERF_JOIN(hbPerfSite_,__LINE__))
#define PERF_FUNCTION() PERF_SCOPE(nullptr)
#define HB_PERF_EVENT(call) do { \
    if (auto hbPerfOwner = ::Performance::detail::acquire()) hbPerfOwner->call; \
} while (false)
#define PERF_ALLOC(p,n) HB_PERF_EVENT(allocate(p,n,nullptr))
#define PERF_FREE(p) HB_PERF_EVENT(release(p,nullptr))
#define PERF_ALLOC_NAMED(p,n,pool) HB_PERF_EVENT(allocate(p,n,pool))
#define PERF_FREE_NAMED(p,pool) HB_PERF_EVENT(release(p,pool))
#define PERF_FRAME() HB_PERF_EVENT(frame())
#define PERF_THREAD(name) HB_PERF_EVENT(thread(name))
#define PERF_MESSAGE(msg) HB_PERF_EVENT(message(msg))
#define PERF_PLOT(name,value) HB_PERF_EVENT(plot(name,value))
#define PERF_GPU_SCOPE(gpu,cmd,label) \
    HB_PERF_SITE(label); \
    ::Performance::detail::GpuScope HB_PERF_JOIN(hbGpuScope_,__LINE__); \
    if (::Performance::active() && HB_PERF_JOIN(hbGpuScope_,__LINE__).pin(gpu)) \
        HB_PERF_JOIN(hbGpuScope_,__LINE__).begin(HB_PERF_JOIN(hbPerfSite_,__LINE__), cmd)
#else
#define PERF_FUNCTION() ((void)0)
#define PERF_SCOPE(...) ((void)0)
#define PERF_GPU_SCOPE(...) ((void)0)
#define PERF_ALLOC(...) ((void)0)
#define PERF_FREE(...) ((void)0)
#define PERF_ALLOC_NAMED(...) ((void)0)
#define PERF_FREE_NAMED(...) ((void)0)
#define PERF_FRAME() ((void)0)
#define PERF_THREAD(...) ((void)0)
#define PERF_MESSAGE(...) ((void)0)
#define PERF_PLOT(...) ((void)0)
#endif
