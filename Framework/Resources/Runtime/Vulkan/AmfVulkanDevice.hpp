#pragma once

#include "VulkanContext.hpp"

namespace heisenberg::resource {
// Keep AMF queue submissions isolated while sharing the render adapter and instance.
std::shared_ptr<VkDevice_T> borrowAmfVulkanDevice(const std::shared_ptr<renderer::VulkanContext>&,
                                                  const std::vector<const char*>& extensions);
}
