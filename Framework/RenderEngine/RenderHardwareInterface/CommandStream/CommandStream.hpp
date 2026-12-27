#pragma once

#include "Command.hpp"

#include <span>

namespace heisenberg::RenderHardwareInterface {

class Driver;

class CommandStream {
  public:
#define RENDER_HARDWARE_INTERFACE_QUERY(name, result)
#define RENDER_HARDWARE_INTERFACE_CREATE(name, handle, type)                                                 \
    void name(handle id, type args) {                                                                        \
        commands_.emplace_back(Cmd_##name{id, std::move(args)});                                             \
    }
#define RENDER_HARDWARE_INTERFACE_OP(name, type)                                                             \
    void name(type args) {                                                                                   \
        commands_.emplace_back(Cmd_##name{std::move(args)});                                                 \
    }
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverAPI.inc>
#undef RENDER_HARDWARE_INTERFACE_QUERY
#undef RENDER_HARDWARE_INTERFACE_CREATE
#undef RENDER_HARDWARE_INTERFACE_OP

    void custom(std::function<void()> task) {
        commands_.emplace_back(Custom{std::move(task)});
    }

    void noop() {
        commands_.emplace_back(NoOp{});
    }

    std::span<Command> commands() {
        return commands_;
    }

    bool empty() const {
        return commands_.empty();
    }

    size_t size() const {
        return commands_.size();
    }

    void clear() {
        commands_.clear();
    }

    static void replay(Driver&, std::span<Command>);

  private:
    std::vector<Command> commands_;
};

} // namespace heisenberg::RenderHardwareInterface
