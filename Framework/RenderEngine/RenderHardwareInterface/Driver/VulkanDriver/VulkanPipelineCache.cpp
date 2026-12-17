#include "VulkanPipelineCache.hpp"
#include <algorithm>

namespace heisenberg::RenderHardwareInterface {

VulkanPipeline::~VulkanPipeline() {
    vkDestroyPipeline(program->device, pipeline, nullptr);
    vkDestroyPipelineLayout(program->device, layout, nullptr);
}

std::shared_ptr<VulkanPipeline> VulkanPipelineCache::get(PipelineState key,
                                                        std::shared_ptr<VulkanProgram> program) {
    std::ranges::sort(key.constants);
    std::erase_if(entries_, [](auto& item) { return item.second.expired(); });
    auto& cached = entries_[key];
    if (auto existing = cached.lock()) return existing;

    std::vector<uint32_t> values;
    std::vector<VkSpecializationMapEntry> entries;
    for (auto [id, value] : key.constants) {
        require(entries.empty() || entries.back().constantID != id, "Duplicate specialization constant");
        entries.push_back({id, static_cast<uint32_t>(values.size() * 4), 4});
        values.push_back(value);
    }
    VkSpecializationInfo spec{static_cast<uint32_t>(entries.size()), entries.data(),
                              values.size() * 4, values.data()};
    auto out = std::make_shared<VulkanPipeline>();
    out->program = program;
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &program->layout;
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, program->pushConstantBytes};
    if (push.size) {
        layout.pushConstantRangeCount = 1;
        layout.pPushConstantRanges = &push;
    }
    checkVk(vkCreatePipelineLayout(program->device, &layout, nullptr, &out->layout), "pipeline layout");
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.layout = out->layout;
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = program->module;
    info.stage.pName = program->entry.c_str();
    info.stage.pSpecializationInfo = &spec;
    checkVk(vkCreateComputePipelines(program->device, VK_NULL_HANDLE, 1, &info, nullptr,
                                     &out->pipeline), "compute pipeline");
    cached = out;
    return out;
}

} // namespace heisenberg::RenderHardwareInterface
