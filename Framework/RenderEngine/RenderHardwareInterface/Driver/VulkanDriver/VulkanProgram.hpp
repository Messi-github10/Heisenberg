#pragma once

#include "VulkanSync.hpp"

#include <RenderEngine/RenderHardwareInterface/DriverApi/Program.hpp>

namespace heisenberg::RenderHardwareInterface {

VkDescriptorType descriptorType(BindingType);

struct VulkanProgram {
    explicit VulkanProgram(VkDevice d) : device(d) {}

    ~VulkanProgram();
    void create(const ProgramDescriptor&);
    VkDevice device;
    VkShaderModule module{};
    VkDescriptorSetLayout layout{};
    std::vector<Binding> bindings;
    uint32_t pushConstantBytes = 0;
    std::string entry;
};

} // namespace heisenberg::RenderHardwareInterface
