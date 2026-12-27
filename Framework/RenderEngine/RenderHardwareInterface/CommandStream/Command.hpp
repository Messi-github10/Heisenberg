#pragma once

#include <Resources/Interface/BufferDescriptor.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/DescriptorSet.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/ExternalImage.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/PipelineState.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/PixelBufferDescriptor.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/Program.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/SamplerDescriptor.hpp>
#include <Resources/Interface/Synchronization.hpp>

#include <functional>

namespace heisenberg::RenderHardwareInterface {

struct NoOp {};

struct Custom {
    std::function<void()> run;
};

#define RENDER_HARDWARE_INTERFACE_QUERY(name, result)
#define RENDER_HARDWARE_INTERFACE_CREATE(name, handle, type)                                                 \
    struct Cmd_##name {                                                                                      \
        handle id;                                                                                           \
        type args;                                                                                           \
    };
#define RENDER_HARDWARE_INTERFACE_OP(name, type)                                                             \
    struct Cmd_##name {                                                                                      \
        type args;                                                                                           \
    };
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverAPI.inc>
#undef RENDER_HARDWARE_INTERFACE_CREATE
#undef RENDER_HARDWARE_INTERFACE_OP

using Command = std::variant<
    NoOp,
    Custom
#define RENDER_HARDWARE_INTERFACE_CREATE(name, handle, type) , Cmd_##name
#define RENDER_HARDWARE_INTERFACE_OP(name, type) , Cmd_##name
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverAPI.inc>
#undef RENDER_HARDWARE_INTERFACE_CREATE
#undef RENDER_HARDWARE_INTERFACE_OP
#undef RENDER_HARDWARE_INTERFACE_QUERY
    >;
static_assert(std::is_nothrow_move_constructible_v<Command>);

} // namespace heisenberg::RenderHardwareInterface
