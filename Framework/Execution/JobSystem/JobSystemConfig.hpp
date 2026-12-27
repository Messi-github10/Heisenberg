#pragma once

#include <cstddef>

namespace heisenberg {

enum class JobCategory { Preview, Export, Background };

struct JobSystemConfig {
    unsigned workers = 1;
    std::size_t queueCapacity = 64; // Waiting batches only. Zero disables queueing.
    unsigned previewLimit = 2;
    unsigned exportLimit = 1;
    unsigned backgroundLimit = 1;
};

} // namespace heisenberg
