#pragma once

#include "Color/ColorOutput.hpp"
#include <Platform/Vulkan/VulkanImage.hpp>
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
    platform::VulkanImageRef image() const;
    int64_t position() const;
    bool encoded() const;
    const ColorOutputRequest& outputSelectionMetadata() const;
    void release(platform::VulkanSyncPoint done) const;

private:
    struct Metadata {
        AVRational timeBase{1, 24};
        ColorOutputRequest outputSelection;
        std::string inputPath;
        bool encoded = false;
        bool finishedRec709 = false;
    };
    RenderedFrame(const platform::VulkanImageContext& context, VkExtent2D extent,
                  VkImageUsageFlags usage, effects::GraphImageContract contract,
                  int64_t position, AVRational timeBase);
    // A producer may signal the frame's own timeline directly. Publish only
    // after successful submission so cancellation cannot wait on an unsignaled value.
    platform::VulkanSyncPoint completionSignal() const;
    void publish();
    void complete();
    Metadata& metadata();
    const Metadata& metadata() const;

    struct Storage;
    std::shared_ptr<Storage> storage_;
    platform::VulkanImageContext readbackContext() const;
    friend class ReadbackPool;
    friend class RenderEngine;
};

} // namespace heisenberg::renderer
