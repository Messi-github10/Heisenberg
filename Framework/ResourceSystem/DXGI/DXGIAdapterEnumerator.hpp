#pragma once
#include "../Device/DeviceSelector.hpp"
#include "../Budget/ResourceBudget.hpp"
namespace heisenberg::resource {
std::vector<DeviceInfo> enumerateAdapters(bool validation = false);
struct Observation {
    Domain domain;
    uint64_t budget{}, usage{}, reservation{}, available{}, boundary{};
};
std::vector<Observation> readMemory(const ResourceBudget&);
} // namespace heisenberg::resource
