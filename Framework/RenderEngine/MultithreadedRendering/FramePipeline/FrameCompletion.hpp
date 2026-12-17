#pragma once
#include "../DriverThread/FrameSubmission.hpp"
#include <RenderEngine/GpuResourceManagement/ResourceLifetime/ResourcePointer.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/ResourceInfo.hpp>
#include <Common/VideoFrame.hpp>
#include <functional>
#include <string>
#include <RenderEngine/RenderGraph/GraphResources/GraphResources.hpp>

namespace heisenberg::MultithreadedRendering {

enum class FrameStatus { Succeeded, Expired, Cancelled, Failed };

struct FrameOutput {
    std::shared_ptr<const VideoFrame> image;
    hw::Texture texture;
    GpuResourceManagement::ResourcePointer<const hw::ResourceInfo> hold;
    std::vector<heisenberg::RenderGraph::GraphOutput> graphOutputs;
};

struct FrameCompletion {
    uint64_t requestId, generation;
    int64_t targetFrame;
    FrameStatus status;
    FrameId frame{};
    FrameOutput output;
    std::vector<std::string> diagnostics;
    FrameStatistics statistics;
    std::vector<FrameSubmission> batches;
};
using Receiver = std::function<void(FrameCompletion)>;

} // namespace heisenberg::MultithreadedRendering
