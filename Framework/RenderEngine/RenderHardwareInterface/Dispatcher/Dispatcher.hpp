#pragma once

#include <RenderEngine/RenderHardwareInterface/CommandStream/Command.hpp>

#include <array>

namespace heisenberg::RenderHardwareInterface {

class Driver;

struct Dispatcher {
    using Invoke = void (*)(Driver&, Command&);
    std::array<Invoke, std::variant_size_v<Command>> entries;

    void operator()(Driver& driver, Command& command) const {
        entries.at(command.index())(driver, command);
    }
};

} // namespace heisenberg::RenderHardwareInterface
