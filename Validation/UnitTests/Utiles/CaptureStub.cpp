// Test-only stand-in for the child process launched by TracyContext.
#include <windows.h>
#include <process.h>
#include <filesystem>
#include <fstream>
#include <string_view>

int wmain(int argc, wchar_t** argv) {
    if (argc != 7 || std::wstring_view(argv[5]) != L"-o") return 2;
    const std::filesystem::path output(argv[6]);
    if (output.native().starts_with(L"timeout-")) {
        // Record that the process actually ran, but never connect.
        std::ofstream(output) << GetCurrentProcessId();
        Sleep(15000);
        return 3;
    }
    // A real collector that disconnects while the application is still running.
    const auto tool = std::filesystem::path(argv[0]).parent_path() / "tracy-capture.exe";
    return static_cast<int>(_wspawnl(_P_WAIT, tool.c_str(), L"tracy-capture.exe",
        L"-a", argv[2], L"-p", argv[4], L"-o", argv[6], L"-s", L"1", nullptr));
}
