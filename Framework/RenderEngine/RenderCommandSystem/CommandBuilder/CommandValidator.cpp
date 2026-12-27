#include "CommandValidator.hpp"

#include <RenderEngine/RenderHardwareInterface/DriverApi/CopyLayout.hpp>

#include <algorithm>

namespace heisenberg::RenderCommandSystem {

CommandError::CommandError(size_t i, std::string name, std::string message, std::optional<uint32_t> binding)
    : std::invalid_argument(
          "Command " + std::to_string(i) + " " + name +
          (binding ? "[" + std::to_string(*binding) + "]" : "") + ": " + message
      ),
      index(i), field(std::move(name)), slot(binding) {}

const hw::ResourceInfo&
CommandValidator::pin(hw::ResourceId id, const char* field, std::optional<uint32_t> slot) {
    try {
        refs_.push_back(handles_.acquire(id));
        return *refs_.back();
    } catch (const std::invalid_argument& error) {
        throw CommandError(index_, field, error.what(), slot);
    }
}

void CommandValidator::buffer(
    hw::BufferRange r,
    hw::Usage usage,
    const char* field,
    std::optional<uint32_t> slot
) {
    const auto& d = std::get<hw::BufferDescriptor>(pin(r.buffer.id(), field, slot).description);
    if (!hw::has(d.usage, usage) || !r.size || r.offset > d.size || r.size > d.size - r.offset) {
        throw CommandError(index_, field, "Invalid buffer usage or range", slot);
    }
    if (usage == hw::Usage::Storage || usage == hw::Usage::Uniform) {
        bool uniform = usage == hw::Usage::Uniform;
        auto alignment = uniform ? caps_.uniformAlignment : caps_.storageAlignment;
        auto limit = uniform ? caps_.maxUniformRange : caps_.maxStorageRange;
        if (!alignment || r.offset % alignment || r.size > limit) {
            throw CommandError(index_, field, "Misaligned offset or excessive range", slot);
        }
    }
}

void CommandValidator::binding(const hw::Descriptor& d, hw::BindingType type) {
    using enum hw::BindingType;
    if (type == UniformBuffer || type == StorageBuffer) {
        auto range = std::get_if<hw::BufferRange>(&d.resource);
        if (!range) {
            throw CommandError(index_, "bindings", "Expected buffer", d.slot);
        }
        buffer(*range, type == UniformBuffer ? hw::Usage::Uniform : hw::Usage::Storage, "bindings", d.slot);
        return;
    }
    auto image = std::get_if<hw::ImageBinding>(&d.resource);
    if (!image || bool(image->sampler) != (type == CombinedSampler)) {
        throw CommandError(index_, "bindings", "Incompatible image or sampler", d.slot);
    }
    const auto& view = std::get<hw::ViewInfo>(pin(image->view.id(), "bindings", d.slot).description);
    // A view can outlive a closed parent handle. Also protect an open pool
    // texture against reassignment while a list holds its view.
    if (handles_.valid(view.parent.id())) {
        pin(view.parent.id(), "bindings", d.slot);
    }
    auto usage = type == StorageImage ? hw::Usage::Storage : hw::Usage::Sampled;
    if (!hw::has(view.texture.usage, usage) || !view.levels || view.baseMip >= view.texture.levels ||
        view.levels > view.texture.levels - view.baseMip || (type == StorageImage && view.levels != 1)) {
        throw CommandError(index_, "bindings", "Incompatible texture view", d.slot);
    }
    if (image->sampler) {
        const auto& s =
            std::get<hw::SamplerDescriptor>(pin(image->sampler.id(), "bindings", d.slot).description);
        if (s.magnification == hw::Filter::Linear || s.minification == hw::Filter::Linear ||
            s.mip == hw::Filter::Linear) {
            auto fmt = std::ranges::find(caps_.formats, view.texture.format, &hw::FormatSupport::format);
            if (fmt == caps_.formats.end() || !fmt->linearFilter) {
                throw CommandError(index_, "bindings", "Unsupported linear filtering", d.slot);
            }
        }
    }
}

hw::Groups CommandValidator::dispatch(
    hw::Pipeline pipeline,
    hw::Extent extent,
    std::span<const hw::Descriptor> bindings,
    size_t bytes
) {
    const auto& layout = std::get<hw::ComputeLayout>(pin(pipeline.id(), "pipeline").description);
    if (bytes % 4 || bytes != layout.pushConstantBytes || bytes > caps_.maxPushConstantBytes) {
        throw CommandError(index_, "constants", "Size must match the compute layout and device limit");
    }
    auto [x, y, z] = layout.localSize;
    auto max = caps_.maxLocalSize;
    if (!x || !y || !z || x > max.x || y > max.y || z > max.z || uint64_t(x) * y > caps_.maxInvocations / z) {
        throw CommandError(index_, "localSize", "Invalid shader workgroup size");
    }
    auto divide = [](uint32_t n, uint32_t local) { return n / local + (n % local != 0); };
    hw::Groups groups{divide(extent.width, x), divide(extent.height, y), divide(extent.depth, z)};
    max = caps_.maxGroups;
    if (!groups.x || !groups.y || !groups.z || groups.x > max.x || groups.y > max.y || groups.z > max.z) {
        throw CommandError(index_, "groups", "Empty or oversized dispatch");
    }

    for (size_t i = 0; i < bindings.size(); ++i) {
        const auto& d = bindings[i];
        if (i && bindings[i - 1].slot == d.slot) {
            throw CommandError(index_, "bindings", "Duplicate slot", d.slot);
        }
        auto it = std::ranges::find(layout.bindings, d.slot, &hw::Binding::slot);
        if (it == layout.bindings.end()) {
            throw CommandError(index_, "bindings", "Unexpected slot", d.slot);
        }
        binding(d, it->type);
    }
    for (auto expected : layout.bindings) {
        if (std::ranges::find(bindings, expected.slot, &hw::Descriptor::slot) == bindings.end()) {
            throw CommandError(index_, "bindings", "Missing slot", expected.slot);
        }
    }
    if (bindings.size() != layout.bindings.size()) {
        throw CommandError(index_, "pipeline", "Duplicate slot in pipeline layout");
    }
    return groups;
}

void CommandValidator::copy(const CopyCommand& command) {
    using enum hw::Usage;
    try {
        std::visit(
            [&](const auto& c) {
                using T = std::decay_t<decltype(c)>;
                if constexpr (std::is_same_v<T, hw::CopyBuffer>) {
                    buffer({c.source, c.srcOffset, c.size}, CopySrc, "source");
                    buffer({c.target, c.dstOffset, c.size}, CopyDst, "target");
                    if (c.source == c.target && c.srcOffset + c.size > c.dstOffset &&
                        c.dstOffset + c.size > c.srcOffset) {
                        throw CommandError(index_, "range", "Overlapping buffer copy");
                    }
                } else if constexpr (std::is_same_v<T, hw::CopyTexture>) {
                    auto& src = pin(c.source.id(), "source");
                    auto& dst = pin(c.target.id(), "target");
                    hw::validateTextureCopy(
                        c, std::get<hw::TextureDescriptor>(src.description),
                        std::get<hw::TextureDescriptor>(dst.description)
                    );
                } else {
                    const auto& p = c.layout;
                    constexpr bool upload = std::is_same_v<T, BufferToTexture>;
                    auto& t = pin(p.texture.id(), "texture");
                    auto layout = hw::pixelLayout(p, std::get<hw::TextureDescriptor>(t.description), upload);
                    buffer({p.buffer, p.offset, layout.bytes}, upload ? CopySrc : CopyDst, "buffer");
                }
            },
            command
        );
    } catch (const CommandError&) {
        throw;
    } catch (const std::invalid_argument& error) {
        throw CommandError(index_, "region", error.what());
    }
}

void CommandValidator::draw(const DrawCommand& d) {
    if (!d.count || !d.instances || uint64_t(d.firstInstance) + d.instances > UINT64_C(0x100000000)) {
        throw CommandError(index_, "draw", "Invalid draw or instance range");
    }
    buffer(d.vertices, hw::Usage{}, "vertices");
    if (!d.stride || d.vertices.size < d.stride) {
        throw CommandError(index_, "stride", "Invalid vertex stride");
    }
    uint64_t end = uint64_t(d.first) + d.count;
    if (d.indices) {
        buffer(*d.indices, hw::Usage{}, "indices");
        auto width = d.indexType == IndexType::UInt16 ? 2u : 4u;
        if (d.indices->offset % width || end > d.indices->size / width) {
            throw CommandError(index_, "indices", "Invalid index range");
        }
    } else if (end > d.vertices.size / d.stride) {
        throw CommandError(index_, "vertices", "Invalid vertex range");
    }
    throw CommandError(index_, "draw", "Graphics pipelines are not supported by this driver");
}

} // namespace heisenberg::RenderCommandSystem
