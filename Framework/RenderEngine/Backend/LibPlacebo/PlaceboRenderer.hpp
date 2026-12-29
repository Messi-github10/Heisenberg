//
// Created by NiceFold on 2026/6/30.
//

#pragma once

#include "PlaceboRenderConfig.hpp"

#include <memory>

#include <Common/NonCopy.hpp>

namespace heisenberg {
namespace renderer {

struct VideoOutput;

class PlaceboRenderer : public NonCopy {
  public:
    explicit PlaceboRenderer(pl_gpu gpu);
    ~PlaceboRenderer();

    PlaceboRenderer(PlaceboRenderer&&) = delete;
    PlaceboRenderer& operator=(PlaceboRenderer&&) = delete;

    bool render(const pl_frame* image, const pl_frame* target, PlaceboPass pass);
    bool presentVideo(const pl_frame&, const pl_frame&, const VideoOutput&);
    static bool render(pl_renderer renderer, const pl_frame* image, const pl_frame* target, PlaceboPass pass);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace renderer
} // namespace heisenberg
