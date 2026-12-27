#pragma once

#include "GraphResourceHandle.hpp"

#include <RenderEngine/RenderGraph/TransientAllocator/TransientResource.hpp>

#include <string>

namespace heisenberg::RenderGraph {

namespace gpu = heisenberg::resource::gpu;
namespace hw = heisenberg::RenderHardwareInterface;

enum class Source { Transient, Imported, Persistent };
enum class AlphaMode { Unspecified, Opaque, Straight, Premultiplied };

struct ImageContract {
    std::string colorSpace;
    AlphaMode alpha = AlphaMode::Unspecified;
    bool operator==(const ImageContract&) const = default;
};

struct GraphResourceDesc {
    std::string name;
    ResourceSpec spec;
    Source source = Source::Transient;
    ImageContract contract;
    bool initialized = false;
    bool allowAlias = true;

    ResourceType type() const {
        return std::holds_alternative<hw::BufferDescriptor>(spec) ? ResourceType::Buffer
                                                                  : ResourceType::Image;
    }

    uint64_t length() const {
        if (auto* b = std::get_if<hw::BufferDescriptor>(&spec)) {
            return b->size;
        }
        return std::get<hw::TextureDescriptor>(spec).levels;
    }

    hw::Usage usage() const {
        return std::visit([](const auto& d) { return d.usage; }, spec);
    }
};

} // namespace heisenberg::RenderGraph
