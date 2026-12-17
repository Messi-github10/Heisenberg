#pragma once
#include "VulkanPipelineCache.hpp"
#include "VulkanSamplerCache.hpp"
#include "VulkanTexture.hpp"
#include "../../DriverApi/DescriptorSet.hpp"

#include <RenderEngine/GpuResourceManagement/ResourceLifetime/ResourceManager.hpp>

namespace heisenberg::RenderHardwareInterface {

using VulkanResources = GpuResourceManagement::ResourceManager;
struct VulkanDescriptors {
    explicit VulkanDescriptors(VkDevice d) : device(d) {}
    ~VulkanDescriptors();
    void bind(VkCommandBuffer, const VulkanResources&, const Dispatch&, VkPhysicalDevice);
    VkDevice device;
    VkDescriptorPool pool{};
};

} // namespace heisenberg::RenderHardwareInterface
