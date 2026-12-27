#include "VulkanProgram.hpp"

#include <set>

namespace heisenberg::RenderHardwareInterface {

VkDescriptorType descriptorType(BindingType type) {
    switch (type) {
    case BindingType::StorageBuffer:
        return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    case BindingType::UniformBuffer:
        return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    case BindingType::SampledImage:
        return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    case BindingType::StorageImage:
        return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    case BindingType::CombinedSampler:
        return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
    throw std::invalid_argument("Unknown binding type");
}

void VulkanProgram::create(const ProgramDescriptor& p) {
    require(
        p.stage == Stage::Compute && !p.entry.empty() && p.code.size() >= 5 && p.code.front() == 0x07230203,
        "Expected compute SPIR-V"
    );
    pushConstantBytes = p.pushConstantBytes;
    bindings = p.bindings;
    entry = p.entry;
    std::set<uint32_t> slots;
    std::vector<VkDescriptorSetLayoutBinding> layoutBindings;
    for (auto binding : bindings) {
        require(slots.insert(binding.slot).second, "Duplicate shader binding");
        layoutBindings.push_back(
            {binding.slot, descriptorType(binding.type), 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}
        );
    }
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = static_cast<uint32_t>(layoutBindings.size());
    info.pBindings = layoutBindings.data();
    VkDescriptorSetLayoutSupport support{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT};
    vkGetDescriptorSetLayoutSupport(device, &info, &support);
    require(support.supported, "Unsupported descriptor set layout");
    checkVk(vkCreateDescriptorSetLayout(device, &info, nullptr, &layout), "descriptor layout");
    VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    shader.codeSize = p.code.size() * sizeof(uint32_t);
    shader.pCode = p.code.data();
    checkVk(vkCreateShaderModule(device, &shader, nullptr, &module), "shader module");
}

VulkanProgram::~VulkanProgram() {
    vkDestroyShaderModule(device, module, nullptr);
    vkDestroyDescriptorSetLayout(device, layout, nullptr);
}

} // namespace heisenberg::RenderHardwareInterface
