#pragma once
#include "DriverTypes.hpp"
#include <future>

namespace heisenberg::RenderHardwareInterface {

enum class Access { TransferRead, TransferWrite, ComputeRead, ComputeWrite, ComputeReadWrite };
struct Barrier { ResourceId resource; Access before, after; };
struct Completion {
    uint64_t value = 0;
    std::shared_future<void> done;
    uint64_t owner = 0;
    uint64_t recording = 0;
    void wait() const { done.get(); }
    bool ready() const { return done.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }
};

} // namespace heisenberg::RenderHardwareInterface
