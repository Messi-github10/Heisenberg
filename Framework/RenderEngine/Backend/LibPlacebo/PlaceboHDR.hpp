#pragma once
#include "PlaceboRenderConfig.hpp"
#include <RenderEngine/ColorManagement/Output/OutputTarget.hpp>

namespace heisenberg::renderer {
pl_color_space normalizedVideo();
bool renderVideo(pl_renderer, const pl_frame&, const pl_frame&, PlaceboPass, const VideoOutput&);
} // namespace heisenberg::renderer
