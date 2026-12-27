#pragma once

#include <RenderEngine/RenderGraph/GraphResources/GraphResources.hpp>
#include <RenderEngine/RenderCommandSystem/CommandBuilder/CommandBuilder.hpp>

namespace heisenberg::RenderGraph {

namespace rc = heisenberg::RenderCommandSystem;

struct PassParameters {
    hw::Pipeline pipeline;
    hw::Extent extent;
    hw::Bytes bytes;
    uint32_t cost = 1;
};

class PassContext {
  public:
    PassId id() const {
        return pass_.id;
    }

    std::span<const std::byte> parameters() const {
        return parameters_.bytes;
    }

    hw::Extent extent() const {
        return parameters_.extent;
    }

    hw::Pipeline pipeline() const {
        return parameters_.pipeline;
    }

    hw::BufferRange buffer(GraphResourceHandle, hw::Access, Range = {}) const;
    hw::Texture texture(GraphResourceHandle, hw::Access, uint32_t mip = 0) const;
    hw::View view(GraphResourceHandle, hw::Access, Range = {}) const;

  private:
    friend class GraphExecutor;
    friend class OfflineRecordingFixture;

    PassContext(const GraphResources& resources, const PassNode& pass, const PassParameters& params)
        : resources_(resources), pass_(pass), parameters_(params) {}

    NodeId check(GraphResourceHandle, ResourceType, hw::Access, Range) const;
    const GraphResources& resources_;
    const PassNode& pass_;
    const PassParameters& parameters_;
};

} // namespace heisenberg::RenderGraph
