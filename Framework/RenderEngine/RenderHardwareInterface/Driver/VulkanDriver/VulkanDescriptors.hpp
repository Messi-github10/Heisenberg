#pragma once

#include "VulkanPipelineCache.hpp"
#include "VulkanSamplerCache.hpp"
#include "VulkanTexture.hpp"

#include <RenderEngine/RenderHardwareInterface/DriverApi/DescriptorSet.hpp>

#include <RenderEngine/RenderHardwareInterface/Driver/Lifetime/DriverResourceRegistry.hpp>

namespace heisenberg::RenderHardwareInterface {

using VulkanResources = DriverResourceRegistry;

struct VulkanDescriptors {
    explicit VulkanDescriptors(VkDevice d) : device(d) {}

    ~VulkanDescriptors();
    void bind(VkCommandBuffer, const VulkanResources&, const Dispatch&, VkPhysicalDevice);
    VkDevice device;
    // One slot per dispatch in a batch. A new batch starts only after the
    // preceding submission has drained, so its sets may be overwritten.
    void begin();
    VulkanDescriptors(const VulkanDescriptors&) = delete;
    VulkanDescriptors& operator=(const VulkanDescriptors&) = delete;

  private:
    struct Set {
        VkDescriptorPool pool{};
        VkDescriptorSet handle{};
        // Updating a set requires the original layout. The cache must not
        // keep retired programs (and their RHI handles) alive.
        std::weak_ptr<VulkanProgram> owner;
    };

    using Layout = std::vector<std::pair<uint32_t, BindingType>>;

    struct Group {
        std::vector<Set> sets;
        size_t used = 0;
    };

    std::map<Layout, Group> groups_;
    VkDescriptorSet acquire(const std::shared_ptr<VulkanProgram>&);
};

} // namespace heisenberg::RenderHardwareInterface
