#pragma once

#include <optional>
#include <thread>

namespace heisenberg {

struct ThreadConfig {
    unsigned hardwareThreads = std::thread::hardware_concurrency();
    unsigned minWorkers = 1;
    unsigned maxWorkers = 16;
    std::optional<unsigned> workerOverride;

    unsigned workerCount() const;
};

} // namespace heisenberg
