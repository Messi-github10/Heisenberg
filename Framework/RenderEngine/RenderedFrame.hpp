#pragma once

#include "Color/ColorOutput.hpp"
#include "FilterGraph/Common/FilterCommon.hpp"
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
    filtergraph::VulkanImageRef image() const;
    int64_t position() const;
    bool encoded() const;
    const ColorOutputRequest& outputSelectionMetadata() const;
    void release(filtergraph::VulkanSyncPoint done) const;

private:
    struct Metadata {
        AVRational timeBase{1, 24};
        ColorOutputRequest outputSelection;
        std::string inputPath;
        bool encoded = false;
        bool finishedRec709 = false;
    };
    RenderedFrame(const filtergraph::VulkanGraphContext& context, VkExtent2D extent,
                  VkImageUsageFlags usage, filtergraph::GraphImageContract contract,
                  int64_t position, AVRational timeBase);
    void complete(filtergraph::VulkanSyncPoint submitted = {});
    Metadata& metadata();
    const Metadata& metadata() const;

    struct Storage;
    std::shared_ptr<Storage> storage_;
    friend class RenderEngine;
};

} // namespace heisenberg::renderer
