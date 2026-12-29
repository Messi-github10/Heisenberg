#pragma once
#include <Common/VideoFrame.hpp>
#include <Models/Clip.hpp>

namespace heisenberg::graphics {
inline constexpr int defaultSeconds = 5;
bool isStillPath(const std::string& path);
// Returns an immutable source picture. UI editing, preview and delivery share
// the same rasterizer and source color declaration.
std::shared_ptr<VideoFrame> loadImage(const std::string& path);
std::shared_ptr<VideoFrame> rasterizeTitle(const Clip&, int width, int height);
} // namespace heisenberg::graphics
