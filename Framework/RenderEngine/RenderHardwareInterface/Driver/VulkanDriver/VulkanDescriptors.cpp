#include "VulkanDescriptors.hpp"
#include <algorithm>
#include <set>

namespace heisenberg::RenderHardwareInterface {

VulkanDescriptors::~VulkanDescriptors() { vkDestroyDescriptorPool(device, pool, nullptr); }

void VulkanDescriptors::bind(VkCommandBuffer cmd, const VulkanResources& resources,
                             const Dispatch& dispatch, VkPhysicalDevice gpu) {
    const auto& pipeline = *resources.get<VulkanPipeline>(dispatch.pipeline);
    const auto& program = *pipeline.program;
    const auto& provided = dispatch.descriptors;
    require(provided.size() == program.bindings.size(), "Wrong descriptor count");
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.pipeline);
    if (provided.empty()) return;

    std::map<VkDescriptorType, uint32_t> counts;
    for (auto b : program.bindings) ++counts[descriptorType(b.type)];
    std::vector<VkDescriptorPoolSize> sizes;
    for (auto [type, count] : counts) sizes.push_back({type, count});
    VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    info.maxSets = 1;
    info.poolSizeCount = static_cast<uint32_t>(sizes.size());
    info.pPoolSizes = sizes.data();
    checkVk(vkCreateDescriptorPool(device, &info, nullptr, &pool), "descriptor pool");
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &program.layout;
    VkDescriptorSet set{};
    checkVk(vkAllocateDescriptorSets(device, &alloc, &set), "descriptor set");

    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(gpu, &properties);
    const auto& limits = properties.limits;
    for (auto b : program.bindings) {
        auto it = std::ranges::find(provided, b.slot, &Descriptor::slot);
        require(it != provided.end(), "Missing descriptor binding");
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.dstBinding = b.slot;
        write.descriptorCount = 1;
        write.descriptorType = descriptorType(b.type);
        VkDescriptorBufferInfo buffer{};
        VkDescriptorImageInfo image{};
        if (b.type == BindingType::StorageBuffer || b.type == BindingType::UniformBuffer) {
            const auto& range = std::get<BufferRange>(it->resource);
            const auto& obj = *resources.get<VulkanBuffer>(range.buffer);
            const bool uniform = b.type == BindingType::UniformBuffer;
            obj.check(uniform ? Usage::Uniform : Usage::Storage, range.offset, range.size);
            require(range.size <= (uniform ? limits.maxUniformBufferRange : limits.maxStorageBufferRange) &&
                    range.offset % (uniform ? limits.minUniformBufferOffsetAlignment :
                                              limits.minStorageBufferOffsetAlignment) == 0, "Invalid buffer binding");
            buffer = {obj.buffer, range.offset, range.size};
            write.pBufferInfo = &buffer;
        } else {
            auto binding = std::get<ImageBinding>(it->resource);
            const auto& view = *resources.get<VulkanView>(binding.view);
            const bool storage = b.type == BindingType::StorageImage;
            require(has(view.texture->desc.usage, storage ? Usage::Storage : Usage::Sampled) &&
                    (!storage || view.levels == 1), "Invalid image binding");
            image.imageView = view.view;
            image.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            if (b.type == BindingType::CombinedSampler) {
                auto sampler = resources.get<VulkanSampler>(binding.sampler);
                auto s = sampler->desc;
                if (s.minification == Filter::Linear || s.magnification == Filter::Linear || s.mip == Filter::Linear) {
                    VkFormatProperties props{};
                    vkGetPhysicalDeviceFormatProperties(gpu, nativeFormat(view.texture->desc.format), &props);
                    require(props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT,
                            "Linear filtering unsupported");
                }
                image.sampler = sampler->sampler;
            }
            write.pImageInfo = &image;
        }
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    }
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.layout, 0, 1, &set, 0, nullptr);
}

} // namespace heisenberg::RenderHardwareInterface
