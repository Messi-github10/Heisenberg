#pragma once

#include "Handle.hpp"

namespace heisenberg::RenderHardwareInterface {

using Buffer = Handle<Kind::Buffer>;
using Texture = Handle<Kind::Texture>;
using View = Handle<Kind::View>;
using Sampler = Handle<Kind::Sampler>;
using Program = Handle<Kind::Program>;
using Pipeline = Handle<Kind::Pipeline>;

} // namespace heisenberg::RenderHardwareInterface
