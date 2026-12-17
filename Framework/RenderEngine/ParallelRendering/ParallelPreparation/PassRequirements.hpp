#pragma once
#include <RenderEngine/RenderHardwareInterface/DriverApi/Program.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/Synchronization.hpp>
#include <optional>

namespace heisenberg::ParallelRendering {

namespace hw = heisenberg::RenderHardwareInterface;

struct ImagePort {
    uint32_t slot;
    hw::Access access;
    std::optional<hw::Format> format;
    std::optional<hw::Extent> extent;
};
struct OperatorDescriptor {
    std::string pipeline;
    std::vector<hw::Binding> layout;
    std::vector<ImagePort> images;
};
struct ImageRequirement {
    uint32_t slot;
    hw::Format format;
    hw::Extent extent;
    hw::Access access;
    hw::Usage usage;
};
struct PassRequirements {
    std::string pipeline;
    std::vector<hw::Binding> layout;
    std::vector<ImageRequirement> images;
    size_t parameterBytes = 0;
    static PassRequirements extract(const OperatorDescriptor&, hw::Extent input, hw::Extent output,
                                    hw::Format workingFormat, size_t parameterBytes);
};

} // namespace heisenberg::ParallelRendering
