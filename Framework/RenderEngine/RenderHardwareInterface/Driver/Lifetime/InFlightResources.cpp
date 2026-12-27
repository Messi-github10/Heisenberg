#include "InFlightResources.hpp"

#include <stdexcept>

namespace heisenberg::RenderHardwareInterface {

void InFlightResources::submit(uint64_t point, Batch resources) {
    if (!point || !batches_.try_emplace(point, std::move(resources)).second) {
        throw std::logic_error("Invalid or duplicate GPU submission");
    }
}

void InFlightResources::collect(uint64_t completed) {
    batches_.erase(batches_.begin(), batches_.upper_bound(completed));
}

} // namespace heisenberg::RenderHardwareInterface
