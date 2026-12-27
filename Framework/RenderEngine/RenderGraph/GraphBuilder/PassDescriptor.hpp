#pragma once

#include <RenderEngine/RenderGraph/GraphResources/ResourceAccess.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/Program.hpp>

#include <functional>

namespace heisenberg::RenderCommandSystem {
class CommandBuilder;
}

namespace heisenberg::RenderGraph {

class PassContext;
enum class PassType { Compute, Copy };

struct PassDescriptor {
    std::string name;
    PassType type = PassType::Compute;
    bool sideEffect = false;
    std::string program;
    std::vector<hw::Binding> layout;
    uint32_t parameterBytes = 0;
};

using Record = std::function<void(const PassContext&, heisenberg::RenderCommandSystem::CommandBuilder&)>;

} // namespace heisenberg::RenderGraph
