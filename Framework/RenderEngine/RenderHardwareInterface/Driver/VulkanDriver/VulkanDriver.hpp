#pragma once

#include <RenderEngine/RenderHardwareInterface/Driver/DriverBase.hpp>
#include <Resources/Device/DeviceManager.hpp>

#include "VulkanDescriptors.hpp"
#include "VulkanInterop.hpp"

namespace heisenberg::RenderHardwareInterface {

class VulkanDriver final : public DriverBase {
  public:
    VulkanDriver(resource::DeviceLease, MemoryAllocator&, VkPhysicalDevice, VkDevice, VkQueue, uint32_t);
    ~VulkanDriver() override;
    const Dispatcher& dispatcher() const override;
    void begin(uint64_t point) override;
    void submitBatch() override;
    void finish() override;
#define RENDER_HARDWARE_INTERFACE_QUERY(name, result) result name() const override;
#define RENDER_HARDWARE_INTERFACE_CREATE(name, handle, type) void name(handle, const type&) override;
#define RENDER_HARDWARE_INTERFACE_OP(name, type) void name(const type&) override;
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverAPI.inc>
#undef RENDER_HARDWARE_INTERFACE_QUERY
#undef RENDER_HARDWARE_INTERFACE_CREATE
#undef RENDER_HARDWARE_INTERFACE_OP

  private:
    void abortBatch() noexcept override;
    void pixels(const PixelBufferDescriptor&, bool upload);
    resource::DeviceLease lease_;
    VkPhysicalDevice gpu_;
    VkDevice device_;
    uint32_t family_;
    MemoryAllocator& allocator_;
    VulkanCommands commands_;
    VulkanResources resources_;
    // Staging slots for small, frequently changing constant blocks. Each
    // upload in one submission owns a distinct slot until finish().
    std::vector<std::shared_ptr<VulkanBuffer>> uploadSlots_;
    size_t uploadIndex_ = 0;
    VulkanDescriptors descriptors_{device_};
    VulkanPipelineCache pipelines_;
    VulkanSamplerCache samplers_;
    std::vector<ResourceId> borrowedIds_;
    std::vector<std::function<void()>> readbacks_;
    std::vector<std::shared_ptr<VulkanImageLease>> borrowed_;
    Pipeline boundPipeline_;
    uint64_t point_ = 0;
    bool gpuFinished_ = false;
    bool exportedTimeline_ = false;
};

} // namespace heisenberg::RenderHardwareInterface
