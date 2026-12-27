#pragma once

#include <RenderEngine/RenderCommandSystem/CommandList/CommandList.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverApiForward.hpp>

namespace heisenberg::RenderCommandSystem {

struct PassContext {
    hw::DriverApi& driver;
    uint64_t pass;
};

struct ExecutionStats {
    size_t dispatches = 0, copies = 0, bindings = 0;
};

class CommandExecutor {
  public:
    static ExecutionStats execute(PassContext, std::span<CommandList>);

    static ExecutionStats execute(PassContext pass, CommandList& list) {
        return execute(pass, std::span(&list, 1));
    }
};

} // namespace heisenberg::RenderCommandSystem
