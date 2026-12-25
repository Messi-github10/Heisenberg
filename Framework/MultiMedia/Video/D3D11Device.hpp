#pragma once
#include <ResourceSystem/Device/DeviceManager.hpp>
struct AVBufferRef;
namespace heisenberg {
AVBufferRef* wrapD3D11Device(const resource::DeviceLease&,bool decode);
}
