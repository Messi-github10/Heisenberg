#include "DriverFactory.hpp"

namespace heisenberg::RenderHardwareInterface {

// The backend owns platform access and validates the shared device contract.
std::unique_ptr<DriverBase> createBackendDriver(bool validation);

std::unique_ptr<DriverBase> createDriver(const DriverConfig& config) {
    if (!config.commandCapacity) {
        throw std::invalid_argument("Invalid RenderHardwareInterface command capacity");
    }
    return createBackendDriver(config.enableValidation);
}

} // namespace heisenberg::RenderHardwareInterface
