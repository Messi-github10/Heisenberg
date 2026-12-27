#pragma once
#include <ResourceSystem/Device/IDeviceProvider.hpp>
namespace heisenberg::resource {
std::vector<DeviceInfo> enumerateAdapters(bool validation = false);
std::vector<Observation> readMemory(const ResourceBudget&);
void monitorAdapters(std::stop_token, std::chrono::milliseconds, const std::function<bool(bool)>&);
}
