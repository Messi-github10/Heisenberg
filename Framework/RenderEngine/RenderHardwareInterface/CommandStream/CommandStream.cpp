#include "CommandStream.hpp"

#include <RenderEngine/RenderHardwareInterface/Driver/Driver.hpp>

namespace heisenberg::RenderHardwareInterface {

void CommandStream::replay(Driver& driver, std::span<Command> commands) {
    const auto& table = driver.dispatcher();
    for (auto& command : commands) {
        table(driver, command);
    }
}

} // namespace heisenberg::RenderHardwareInterface
