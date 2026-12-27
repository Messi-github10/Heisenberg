#pragma once

#include <RenderEngine/RenderHardwareInterface/Driver/Driver.hpp>

namespace heisenberg::RenderHardwareInterface {

template <class Backend> const Dispatcher& makeDispatcher() {
    static const Dispatcher table{{
        [](Driver&, Command&) {},
        [](Driver&, Command& c) { std::get<Custom>(c).run(); },
#define RENDER_HARDWARE_INTERFACE_QUERY(name, result)
#define RENDER_HARDWARE_INTERFACE_CREATE(name, handle, type)                                                 \
    [](Driver& d, Command& c) {                                                                              \
        auto& op = std::get<Cmd_##name>(c);                                                                  \
        static_cast<Backend&>(d).name(op.id, op.args);                                                       \
    },
#define RENDER_HARDWARE_INTERFACE_OP(name, type)                                                             \
    [](Driver& d, Command& c) { static_cast<Backend&>(d).name(std::get<Cmd_##name>(c).args); },
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverAPI.inc>
#undef RENDER_HARDWARE_INTERFACE_QUERY
#undef RENDER_HARDWARE_INTERFACE_CREATE
#undef RENDER_HARDWARE_INTERFACE_OP
    }};
    return table;
}

} // namespace heisenberg::RenderHardwareInterface
