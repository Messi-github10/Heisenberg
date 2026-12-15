#pragma once
#include <filesystem>
#include <string_view>

namespace Performance {
struct Options {
    std::filesystem::path output;
    std::filesystem::path capture;
    unsigned timeoutMs = 10000;
};
#ifdef HB_PERFORMANCE_ENABLED
bool start(const Options&);
bool active() noexcept;
bool shutdown();
#else
inline constexpr bool active() noexcept { return false; }
inline bool shutdown() { return true; }
#endif
inline bool initialize(int argc, char** argv, const Options& options = {}) {
    for (int i=1; i<argc; ++i) {
        if (std::string_view(argv[i]) == "--PerformanceAnalyze") {
#ifdef HB_PERFORMANCE_ENABLED
            return start(options);
#else
            return false;
#endif
        }
    }
    return !active();
}
}

#ifdef HB_PERFORMANCE_ENABLED
#include <optional>
#include <tracy/Tracy.hpp>
#define PERF_SCOPE(label) \
    static constexpr tracy::SourceLocationData TracyConcat(hbLocation, __LINE__) \
        { label, TracyFunction, __FILE__, __LINE__, 0 }; \
    std::optional<tracy::ScopedZone> TracyConcat(hbZone, __LINE__); \
    if (Performance::active()) TracyConcat(hbZone, __LINE__).emplace( \
        &TracyConcat(hbLocation, __LINE__))
#define PERF_FUNCTION() PERF_SCOPE(nullptr)
#define HB_PERF_EVENT(expr) do { if (Performance::active()) { expr; } } while (false)
#define PERF_ALLOC(p,n) HB_PERF_EVENT(TracyAlloc(p,n))
#define PERF_FREE(p) HB_PERF_EVENT(TracyFree(p))
#define PERF_ALLOC_NAMED(p,n,pool) HB_PERF_EVENT(TracyAllocN(p,n,pool))
#define PERF_FREE_NAMED(p,pool) HB_PERF_EVENT(TracyFreeN(p,pool))
#define PERF_FRAME() HB_PERF_EVENT(FrameMark)
#define PERF_THREAD(name) HB_PERF_EVENT(tracy::SetThreadName(name))
#define PERF_MESSAGE(msg) HB_PERF_EVENT(TracyMessageL(msg))
#define PERF_PLOT(name,value) HB_PERF_EVENT(TracyPlot(name,value))
#else
#define PERF_FUNCTION() ((void)0)
#define PERF_SCOPE(...) ((void)0)
#define PERF_ALLOC(...) ((void)0)
#define PERF_FREE(...) ((void)0)
#define PERF_ALLOC_NAMED(...) ((void)0)
#define PERF_FREE_NAMED(...) ((void)0)
#define PERF_FRAME() ((void)0)
#define PERF_THREAD(...) ((void)0)
#define PERF_MESSAGE(...) ((void)0)
#define PERF_PLOT(...) ((void)0)
#endif
