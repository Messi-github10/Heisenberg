#include "ThreadConfig.hpp"

#include <algorithm>
#include <stdexcept>

namespace heisenberg {

unsigned ThreadConfig::workerCount() const {
    if (!minWorkers || minWorkers > maxWorkers || workerOverride == 0) {
        throw std::invalid_argument("Invalid worker budget");
    }
    if (workerOverride) {
        return *workerOverride;
    }
    return hardwareThreads ? std::clamp(hardwareThreads / 2, minWorkers, maxWorkers) : 1;
}

} // namespace heisenberg
