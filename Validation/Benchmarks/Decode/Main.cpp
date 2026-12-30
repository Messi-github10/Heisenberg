#include <Utiles/Performance/Benchmark.hpp>
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>
#include <string_view>

// Both the native scenario and the optional MLT reference use this boundary.
int runDecode(int argc, char** argv);

int main(int argc, char** argv) {
    if (argc < 3 || std::string_view(argv[argc - 2]) != "--metrics")
        return runDecode(argc, argv);

    const char* path = argv[argc - 1];
    const int status = runDecode(argc - 2, argv);
    if (status != 0) return status;

    const auto metrics = Performance::processMetrics();
    if (!metrics) {
        std::cerr << "Could not sample decode process metrics\n";
        return 2;
    }
    std::ofstream output(path);
    output << nlohmann::json{{"cpu_ms", metrics->cpuMs}, {"peak_bytes", metrics->peakWorkingSetBytes}};
    output.close();
    if (!output) {
        std::cerr << "Could not write " << path << '\n';
        return 2;
    }
    return 0;
}
