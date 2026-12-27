#pragma once

#include "MultithreadedRendering/RenderThread/RenderThread.hpp"

// Compatibility for existing clients of the preview event loop.
namespace heisenberg::renderer {
using RenderThread = MultithreadedRendering::RenderThread;
}
