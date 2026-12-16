#include "TracyContext.hpp"
#include "GpuPerformance.hpp"
#include <tracy/Tracy.hpp>
#include <tracy/TracyVulkan.hpp>
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <unordered_set>

namespace Performance {
namespace fs = std::filesystem;
// The SDK has one global client, even for contexts created outside the registry.
static std::mutex sdkLifecycle;

struct TracyContext::Impl {
    bool start(const Options&);
    bool isConnected() const noexcept;
    bool shutdown() noexcept;

    template<class Predicate>
    bool waitFor(unsigned timeout, Predicate ready) {
        const auto end = GetTickCount64() + timeout;
        while (GetTickCount64() < end) {
            if (process && WaitForSingleObject(process, 0) != WAIT_TIMEOUT) return false;
            if (ready()) return true;
            Sleep(10);
        }
        return false;
    }

    HANDLE process{};
    fs::path output;
    bool started{};
    bool attached{};
    mutable std::atomic_flag disconnected{};
    std::unordered_set<const char*> memoryPlots;
};

TracyContext::TracyContext() : impl(std::make_unique<Impl>()) {}

TracyContext::~TracyContext() { shutdown(); }

bool TracyContext::start(const Options& options) { return impl->start(options); }

bool TracyContext::isConnected() const noexcept { return impl->isConnected(); }

bool TracyContext::shutdown() noexcept { return impl->shutdown(); }

static const tracy::SourceLocationData* location(Site& site) {
    using Location = tracy::SourceLocationData;
    static_assert(sizeof(Location) <= sizeof(site.descriptor) && alignof(Location) <= alignof(Site));
    auto* result = reinterpret_cast<Location*>(site.descriptor);
    std::call_once(site.once, [&] {
        std::construct_at(result, Location{site.name, site.function, site.file, site.line, 0});
    });
    return std::launder(result);
}

void TracyContext::beginCpu(Zone& zone, Site& site) {
    zone.emplace<tracy::ScopedZone>(location(site), TRACY_CALLSTACK, true);
}

void TracyContext::thread(const char* name) { tracy::SetThreadName(name); }

void TracyContext::frame() { FrameMark; }

void TracyContext::message(const char* text) { TracyMessage(text, std::strlen(text)); }

void TracyContext::plot(const char* name, double value) { TracyPlot(name, value); }

void TracyContext::plotMemory(const char* name, uint64_t bytes) {
    // Only the sampler writes these plots. Configure once per name and recording.
    if (impl->memoryPlots.insert(name).second)
        TracyPlotConfig(name, tracy::PlotFormatType::Memory, true, false, 0);
    TracyPlot(name, static_cast<int64_t>(bytes));
}

void TracyContext::allocate(const void* p, size_t bytes, const char* pool) {
    if (pool) { TracyAllocN(p, bytes, pool); }
    else { TracyAlloc(p, bytes); }
}

void TracyContext::release(const void* p, const char* pool) {
    if (pool) { TracyFreeN(p, pool); }
    else { TracyFree(p); }
}

struct TracyContext::GpuHandle { TracyVkCtx ctx; };

TracyContext::GpuHandle* TracyContext::createGpu(const GpuPerformanceConfig& cfg) {
    return new GpuHandle{TracyVkContext(cfg.physical, cfg.device, cfg.queue, cfg.scratch)};
}

void TracyContext::destroyGpu(GpuHandle* handle) {
    TracyVkDestroy(handle->ctx);
    delete handle;
}

void TracyContext::beginGpu(GpuHandle* handle, Zone& zone, Site& site, void* command) {
    zone.emplace<tracy::VkCtxScope>(handle->ctx, location(site), static_cast<VkCommandBuffer>(command), true);
}

void TracyContext::collect(GpuHandle* handle, void* command) {
    TracyVkCollect(handle->ctx, static_cast<VkCommandBuffer>(command));
}

bool TracyContext::Impl::isConnected() const noexcept {
    if (!attached || disconnected.test()) return false;
    if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT && TracyIsConnected) return true;
    if (!disconnected.test_and_set())
        std::fprintf(stderr, "Performance: capture disconnected unexpectedly, trace may be incomplete\n");
    return false;
}

bool TracyContext::Impl::shutdown() noexcept {
    if (!started) return true;
    const bool connected = isConnected();
    // A helper that failed to handshake must not keep the SDK waiting for a reply.
    if (!attached && process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
        TerminateProcess(process, 1);
    attached = false;
    {
        std::lock_guard lock(sdkLifecycle);
        tracy::ShutdownProfiler();
        started = false;
    }
    memoryPlots.clear();
    if (!process) return false;
    DWORD code = 1;
    if (WaitForSingleObject(process, connected ? 30000 : 1000) == WAIT_OBJECT_0)
        GetExitCodeProcess(process, &code);
    else {
        std::fprintf(stderr, "Performance: capture did not exit in time, stopping child process\n");
        TerminateProcess(process, 1);
        WaitForSingleObject(process, 2000);
    }
    CloseHandle(process);
    process = nullptr;
    std::error_code ec;
    if (!connected) return false;
    if (code != 0)
        std::fprintf(stderr, "Performance: capture exited with code %lu: %ls\n", code, output.c_str());
    else if (!fs::is_regular_file(output, ec))
        std::fprintf(stderr, "Performance: trace missing or not a regular file: %ls\n", output.c_str());
    else if (fs::file_size(output, ec) == 0 || ec)
        std::fprintf(stderr, "Performance: trace empty or unreadable: %ls\n", output.c_str());
    else
        return true;
    return false;
}

bool TracyContext::Impl::start(const Options& opts) {
    if (started) {
        std::fprintf(stderr, "Performance: context already started\n");
        return false;
    }
    try {
        wchar_t exe[32768]{};
        const auto length = GetModuleFileNameW(nullptr, exe, 32768);
        if (!length || length >= 32768)
            throw std::system_error(GetLastError(), std::system_category(), "Cannot locate executable");
        const auto tool = opts.capture.empty() ? fs::path(exe).parent_path() / "tracy-capture.exe"
                                               : fs::absolute(opts.capture);
        output = fs::absolute(opts.output.empty()
            ? fs::path("Captures") / ("Heisenberg_" + std::to_string(GetCurrentProcessId())
                + "_" + std::to_string(GetTickCount64()) + ".tracy") : opts.output);
        if (!fs::is_regular_file(tool)) {
            std::fprintf(stderr, "Performance: capture tool not found: %ls\n", tool.c_str());
            return false;
        }
        if (fs::exists(output)) {
            std::fprintf(stderr, "Performance: output already exists: %ls\n", output.c_str());
            return false;
        }
        std::error_code ec;
        fs::create_directories(output.parent_path(), ec);
        if (ec) throw fs::filesystem_error("Cannot create trace directory", output.parent_path(), ec);
        {
            std::lock_guard lock(sdkLifecycle);
            if (TracyIsStarted) {
                std::fprintf(stderr, "Performance: another context owns the Tracy client\n");
                return false;
            }
            tracy::StartupProfiler();
            started = true;
        }
        disconnected.clear();
        if (!waitFor(opts.timeoutMs, [] { return TracyPort != 0; }))
            throw std::runtime_error("Tracy listener timed out");
        auto args = L"\"" + tool.wstring() + L"\" -a 127.0.0.1 -p " + std::to_wstring(TracyPort)
                  + L" -o \"" + output.filename().wstring() + L"\"";
        STARTUPINFOW si{sizeof(si)};
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(tool.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                            nullptr, output.parent_path().c_str(), &si, &pi))
            throw std::system_error(GetLastError(), std::system_category(), "Cannot launch tracy-capture");
        CloseHandle(pi.hThread);
        process = pi.hProcess;
        if (!waitFor(opts.timeoutMs, [] { return TracyIsConnected; })) {
            if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0)
                throw std::runtime_error("Capture process exited before connecting");
            throw std::runtime_error("Capture connection timed out");
        }
        attached = true;
        return true;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Performance: %s\n", e.what());
        shutdown();
        return false;
    }
}

}
