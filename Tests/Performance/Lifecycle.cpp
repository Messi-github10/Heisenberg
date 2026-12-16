#include <Utiles/Performance/IPerformance.hpp>
#include <Utiles/Performance/TracyContext.hpp>
#include <gtest/gtest.h>
#include <windows.h>
#include <fstream>
#include <thread>

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;

Performance::Options recording(const std::string& prefix, bool stub = false) {
    Performance::Options options;
    options.output = fs::path("Captures") / (prefix + "-" + std::to_string(GetCurrentProcessId())
        + "-" + std::to_string(GetTickCount64()) + ".tracy");
    if (stub) {
        wchar_t exe[32768]{};
        GetModuleFileNameW(nullptr, exe, 32768);
        options.capture = fs::path(exe).parent_path() / "PerformanceCaptureStub.exe";
    }
    return options;
}

bool start(const Performance::Options& options) {
    char app[] = "PerformanceTest";
    char analyze[] = "--PerformanceAnalyze";
    char* argv[] = {app, analyze};
    return Performance::initialize(2, argv, options);
}

TEST(Performance, DuplicateInitialization) {
    auto options = recording("duplicate");
    ASSERT_TRUE(start(options));
    EXPECT_FALSE(start(recording("duplicate-registry")));
    Performance::TracyContext second;
    EXPECT_FALSE(second.start(recording("duplicate-sdk")));
    EXPECT_TRUE(Performance::isConnected());
    PERF_FRAME();
    EXPECT_TRUE(Performance::shutdown());
    EXPECT_FALSE(Performance::active());
    EXPECT_FALSE(Performance::isConnected());
    EXPECT_TRUE(fs::is_regular_file(options.output));
}

TEST(Performance, CaptureConnectionTimeout) {
    auto options = recording("timeout", true);
    options.timeoutMs = 1500;
    const auto before = std::chrono::steady_clock::now();
    EXPECT_FALSE(start(options));
    EXPECT_GE(std::chrono::steady_clock::now() - before, 1500ms);
    EXPECT_FALSE(Performance::active());
    EXPECT_FALSE(Performance::isConnected());
    DWORD pid = 0;
    std::ifstream(options.output) >> pid;
    ASSERT_NE(pid, 0u);
    if (HANDLE child = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
        EXPECT_EQ(WaitForSingleObject(child, 0), WAIT_OBJECT_0);
        CloseHandle(child);
    } else {
        EXPECT_EQ(GetLastError(), ERROR_INVALID_PARAMETER);
    }
    fs::remove(options.output);
}

TEST(Performance, CaptureDisconnected) {
    auto options = recording("disconnect", true);
    ASSERT_TRUE(start(options));
    EXPECT_TRUE(Performance::isConnected());
    const auto deadline = std::chrono::steady_clock::now() + 8s;
    while (Performance::isConnected() && std::chrono::steady_clock::now() < deadline) {
        PERF_FRAME();
        std::this_thread::sleep_for(50ms);
    }
    EXPECT_FALSE(Performance::isConnected());
    EXPECT_TRUE(Performance::active());
    EXPECT_FALSE(Performance::shutdown());
    EXPECT_FALSE(Performance::active());
}

TEST(Performance, SaveFailure) {
    auto options = recording("blocked");
    ASSERT_TRUE(start(options));
    // Block file creation after successful startup and before the final write.
    ASSERT_TRUE(fs::create_directory(options.output));
    PERF_FRAME();
    EXPECT_FALSE(Performance::shutdown());
    EXPECT_FALSE(Performance::active());
    fs::remove(options.output);
}
}
