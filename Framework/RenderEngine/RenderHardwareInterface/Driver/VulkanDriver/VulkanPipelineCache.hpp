#pragma once

#include "VulkanProgram.hpp"

#include <RenderEngine/RenderHardwareInterface/DriverApi/PipelineState.hpp>

#include <map>
#include <memory>

namespace heisenberg::RenderHardwareInterface {

struct VulkanPipeline {
    std::shared_ptr<VulkanProgram> program;
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    ~VulkanPipeline();
};

class VulkanPipelineCache {
  public:
    std::shared_ptr<VulkanPipeline> get(PipelineState, std::shared_ptr<VulkanProgram>);

  private:
    std::map<PipelineState, std::weak_ptr<VulkanPipeline>> entries_;
};

} // namespace heisenberg::RenderHardwareInterface
