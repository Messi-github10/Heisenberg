#pragma once

#include "VulkanSync.hpp"

#include <RenderEngine/RenderHardwareInterface/DriverApi/SamplerDescriptor.hpp>

#include <memory>
#include <map>

namespace heisenberg::RenderHardwareInterface {

struct VulkanSampler {
    VkDevice device{};
    VkSampler sampler{};
    SamplerDescriptor desc;
    ~VulkanSampler();
};

class VulkanSamplerCache {
  public:
    std::shared_ptr<VulkanSampler> get(VkDevice, SamplerDescriptor);

  private:
    std::map<SamplerDescriptor, std::weak_ptr<VulkanSampler>> entries_;
};

} // namespace heisenberg::RenderHardwareInterface
