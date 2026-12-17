#include "HandleDebug.hpp"

namespace heisenberg::RenderHardwareInterface {

std::string HandleDebug::describe(ResourceId id) const {
    auto it = live.find(id);
    return (it == live.end() ? "invalid" : it->second) + " #" +
           std::to_string(id.owner) + "/" + std::to_string(id.slot) + "/" +
           std::to_string(id.generation);
}

} // namespace heisenberg::RenderHardwareInterface
