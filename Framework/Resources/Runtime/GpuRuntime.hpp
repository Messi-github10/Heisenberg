#pragma once

#include <Resources/Device/IDeviceProvider.hpp>

namespace heisenberg::renderer {
std::unique_ptr<resource::IDeviceProvider> createGpuDeviceProvider();
bool isRenderDevice(resource::DeviceKey);
void prepareGraphicsLoader();
std::optional<uint64_t> renderAdapterId();
} // namespace heisenberg::renderer
