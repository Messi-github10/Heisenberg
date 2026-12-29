#pragma once

#include "ColorManagement/Core/TransformPlan.hpp"

#include <string>
#include <cstdint>
#include <memory>

extern "C" {
#include <libavutil/rational.h>
}

namespace heisenberg::renderer {

class RenderedFrame {
  public:
    RenderedFrame() = default;
    explicit operator bool() const;

    struct Extent {
        uint32_t width, height;
    };

    Extent extent() const;
    int64_t position() const;
    bool encoded() const;
    bool outputReady() const;
    const color::TransformPlan& colorPlan() const;
    const ColorOutputRequest& outputSelectionMetadata() const;

  private:
    struct Metadata {
        AVRational timeBase{1, 24};
        ColorOutputRequest outputSelection;
        std::string inputPath;
        color::TransformPlan plan;
        bool finishedRec709 = false;
    };

    void publish();
    void complete();
    Metadata& metadata();
    const Metadata& metadata() const;

    struct Storage;
    std::shared_ptr<Storage> storage_;
    friend struct FrameAccess;
    friend class RenderEngine;
};

} // namespace heisenberg::renderer
