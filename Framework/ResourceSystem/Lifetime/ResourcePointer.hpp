#pragma once
#include <ResourceSystem/Interface/HandleTypes.hpp>
#include <memory>

namespace heisenberg::resource::gpu {

namespace hw = heisenberg::RenderHardwareInterface;
template<class T> using ResourcePointer = std::shared_ptr<T>;

} // namespace heisenberg::resource::gpu
