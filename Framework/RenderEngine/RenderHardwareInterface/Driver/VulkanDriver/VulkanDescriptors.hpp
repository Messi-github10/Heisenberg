#pragma once
#include "VulkanPipelineCache.hpp"
#include "VulkanSamplerCache.hpp"
#include "VulkanTexture.hpp"
#include "../../DriverApi/DescriptorSet.hpp"

namespace heisenberg::RenderHardwareInterface {

struct VulkanResources {
    std::map<Buffer, std::shared_ptr<VulkanBuffer>> buffers;
    std::map<Texture, std::shared_ptr<VulkanTexture>> textures;
    std::map<View, std::shared_ptr<VulkanView>> views;
    std::map<Sampler, std::shared_ptr<VulkanSampler>> samplers;
    std::map<Program, std::shared_ptr<VulkanProgram>> programs;
    std::map<Pipeline, std::shared_ptr<VulkanPipeline>> pipelines;
};
struct VulkanDescriptors {
    explicit VulkanDescriptors(VkDevice d) : device(d) {}
    ~VulkanDescriptors();
    void bind(VkCommandBuffer, const VulkanResources&, const Dispatch&, VkPhysicalDevice);
    VkDevice device;
    VkDescriptorPool pool{};
};

} // namespace heisenberg::RenderHardwareInterface
