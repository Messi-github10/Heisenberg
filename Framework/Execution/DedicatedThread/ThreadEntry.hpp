#pragma once

#include <functional>
#include <stop_token>

namespace heisenberg {

struct ThreadEntry {
    // run and cleanup execute on the dedicated thread, including exceptional exits.
    std::function<void(std::stop_token)> run;
    // Called by the requester. Must be thread-safe even during startup and cleanup.
    // Use a persistent signal or a stop-aware wait to avoid lost wakeups.
    std::function<void()> wake;
    std::function<void()> cleanup;
};

} // namespace heisenberg
