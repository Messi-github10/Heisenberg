#pragma once
#include "DriverTypes.hpp"
#include <future>

namespace heisenberg::RenderHardwareInterface {

enum class Access { TransferRead, TransferWrite, ComputeRead, ComputeWrite, ComputeReadWrite };
struct Barrier { ResourceId resource; Access before, after; };
struct Completion {
    uint64_t value;
    std::shared_future<void> done;
    void wait() const { done.get(); }
    bool ready() const { return done.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }
};

} // namespace heisenberg::RenderHardwareInterface
