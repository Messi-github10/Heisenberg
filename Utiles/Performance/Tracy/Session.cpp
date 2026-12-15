#include "../Performance.hpp"
#include <windows.h>
#include <atomic>
#include <thread>
#include <cstdio>

namespace Performance {
namespace fs = std::filesystem;
void sampleMemory(std::stop_token);
void releaseAdapter();

namespace {
std::atomic_bool recording{};
std::jthread sampler;
HANDLE process{};
fs::path output;
bool started{};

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
}

bool active() noexcept { return recording.load(std::memory_order_acquire); }

// Serialize start/stop on the owner thread. All instrumented work must finish before stop.
bool shutdown() {
    if (!started) return true;
    const bool connected = recording.exchange(false) && TracyIsConnected;
    if (sampler.joinable()) {
        sampler.request_stop();
        sampler.join();
    }
    releaseAdapter();
    tracy::ShutdownProfiler();
    started = false;
    if (!process) return false;
    DWORD code = 1;
    if (WaitForSingleObject(process, connected ? 30000 : 1000) == WAIT_OBJECT_0)
        GetExitCodeProcess(process, &code);
    else {
        TerminateProcess(process, 1);
        WaitForSingleObject(process, 2000);
    }
    CloseHandle(process);
    process = nullptr;
    std::error_code ec;
    return connected && code == 0 && fs::file_size(output, ec) > 0 && !ec;
}

bool start(const Options& opts) {
    if (started) return false;
    try {
        wchar_t exe[32768]{};
        if (!GetModuleFileNameW(nullptr, exe, 32768)) return false;
        const auto tool = opts.capture.empty() ? fs::path(exe).parent_path() / "tracy-capture.exe"
                                               : fs::absolute(opts.capture);
        output = fs::absolute(opts.output.empty()
            ? fs::path("Captures") / ("Heisenberg_" + std::to_string(GetCurrentProcessId())
                + "_" + std::to_string(GetTickCount64()) + ".tracy") : opts.output);
        if (!fs::is_regular_file(tool) || fs::exists(output)) return false;
        fs::create_directories(output.parent_path());
        tracy::StartupProfiler();
        started = true;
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
            throw std::runtime_error("Cannot launch tracy-capture");
        CloseHandle(pi.hThread);
        process = pi.hProcess;
        if (!waitFor(opts.timeoutMs, [] { return TracyIsConnected; }))
            throw std::runtime_error("Tracy capture connection failed");
        recording = true;
        sampler = std::jthread(sampleMemory);
        return true;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Performance: %s\n", e.what());
        shutdown();
        return false;
    }
}
}
