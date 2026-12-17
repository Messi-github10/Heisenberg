#pragma once
#include <RenderEngine/RenderHardwareInterface/Handle/HandleTypes.hpp>
#include <memory>

namespace heisenberg::GpuResourceManagement {

namespace hw = heisenberg::RenderHardwareInterface;
template<class T> using ResourcePointer = std::shared_ptr<T>;

} // namespace heisenberg::GpuResourceManagement
