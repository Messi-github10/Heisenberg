#pragma once
#include "VulkanSync.hpp"
#include "../../DriverApi/Program.hpp"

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
    std::string entry;
};

} // namespace heisenberg::RenderHardwareInterface
