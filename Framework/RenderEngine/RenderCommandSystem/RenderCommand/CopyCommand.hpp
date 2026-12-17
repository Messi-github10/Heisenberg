#pragma once
#include "ResourceBindings.hpp"
#include <RenderEngine/RenderHardwareInterface/DriverApi/BufferDescriptor.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/PixelBufferDescriptor.hpp>

namespace heisenberg::RenderCommandSystem {

struct BufferToTexture { hw::PixelBufferDescriptor layout; };
struct TextureToBuffer { hw::PixelBufferDescriptor layout; };
using CopyCommand = std::variant<hw::CopyBuffer, BufferToTexture, TextureToBuffer, hw::CopyTexture>;

} // namespace heisenberg::RenderCommandSystem
