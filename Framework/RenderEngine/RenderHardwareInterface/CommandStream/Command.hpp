#pragma once
#include <ResourceSystem/Interface/BufferDescriptor.hpp>
#include "../DriverApi/DescriptorSet.hpp"
#include "../DriverApi/ExternalImage.hpp"
#include "../DriverApi/PipelineState.hpp"
#include "../DriverApi/PixelBufferDescriptor.hpp"
#include "../DriverApi/Program.hpp"
#include "../DriverApi/SamplerDescriptor.hpp"
#include <ResourceSystem/Interface/Synchronization.hpp>
#include <functional>

namespace heisenberg::RenderHardwareInterface {

struct NoOp {};
struct Custom { std::function<void()> run; };
#define RENDER_HARDWARE_INTERFACE_QUERY(name, result)
#define RENDER_HARDWARE_INTERFACE_CREATE(name, handle, type) struct Cmd_##name { handle id; type args; };
#define RENDER_HARDWARE_INTERFACE_OP(name, type) struct Cmd_##name { type args; };
#include "../DriverApi/DriverAPI.inc"
#undef RENDER_HARDWARE_INTERFACE_CREATE
#undef RENDER_HARDWARE_INTERFACE_OP

using Command = std::variant<NoOp, Custom
#define RENDER_HARDWARE_INTERFACE_CREATE(name, handle, type) , Cmd_##name
#define RENDER_HARDWARE_INTERFACE_OP(name, type) , Cmd_##name
#include "../DriverApi/DriverAPI.inc"
#undef RENDER_HARDWARE_INTERFACE_CREATE
#undef RENDER_HARDWARE_INTERFACE_OP
#undef RENDER_HARDWARE_INTERFACE_QUERY
>;
static_assert(std::is_nothrow_move_constructible_v<Command>);

} // namespace heisenberg::RenderHardwareInterface
