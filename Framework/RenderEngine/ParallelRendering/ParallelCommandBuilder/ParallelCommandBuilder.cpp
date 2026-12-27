#include "ParallelCommandBuilder.hpp"

#include <algorithm>
#include <stdexcept>

namespace heisenberg::ParallelRendering {

namespace {
void dispatch(const CommandBuildContext& c, const hw::HandleAllocator& resources) {
    const auto& req = c.prepared.requirements;
    if (!req.layout.empty()) {
        const auto info = resources.acquire(c.bindings.pipeline.id());
        const auto& layout = std::get<hw::ComputeLayout>(info->description);
        if (layout.bindings.size() != req.layout.size()) {
            throw std::invalid_argument("Operator layout mismatch");
        }
        for (auto binding : req.layout) {
            auto it = std::ranges::find(layout.bindings, binding.slot, &hw::Binding::slot);
            if (it == layout.bindings.end() || it->type != binding.type) {
                throw std::invalid_argument("Operator binding mismatch at " + std::to_string(binding.slot));
            }
        }
    }
    for (const auto& image : req.images) {
        const auto& set = c.bindings.descriptors;
        auto it = std::ranges::find(set, image.slot, &hw::Descriptor::slot);
        auto* value = it == set.end() ? nullptr : std::get_if<hw::ImageBinding>(&it->resource);
        if (!value) {
            throw std::invalid_argument("Missing operator image");
        }
        auto info = resources.acquire(value->view.id());
        const auto& view = std::get<hw::ViewInfo>(info->description);
        auto mip = [&](uint32_t n) { return std::max(1u, n >> std::min(view.baseMip, 31u)); };
        const auto& size = view.texture.size;
        if (view.texture.format != image.format || mip(size.width) != image.extent.width ||
            mip(size.height) != image.extent.height || mip(size.depth) != image.extent.depth) {
            throw std::invalid_argument("Operator image mismatch at " + std::to_string(image.slot));
        }
    }
    c.builder.dispatch(c.bindings.pipeline, c.prepared.output, c.bindings.descriptors, c.prepared.parameters);
}
} // namespace

bool ParallelCommandBuilder::build(RenderTaskContext& ctx, const WorkPartition& part) {
    PartitionResult result;
    for (size_t i = part.begin; i < part.end; ++i) {
        if (ctx.stop.stop_requested()) {
            return false;
        }
        const auto& item = ctx.items.at(i);
        if (result.empty() || result.back().passIndex != item.passIndex) {
            if (!result.empty()) {
                result.back().commands.seal();
            }
            result.push_back({item.passIndex, {}});
        }
        rc::CommandBuilder builder(result.back().commands, ctx.resources, ctx.capabilities);
        CommandBuildContext context{part,    *ctx.snapshot, ctx.prepared.at(i), ctx.bindings.at(i),
                                    builder, ctx.stop};
        if (item.work.record) {
            item.work.record(context);
        } else {
            dispatch(context, *ctx.resources);
        }
    }
    if (ctx.stop.stop_requested()) {
        return false;
    }
    if (!result.empty()) {
        result.back().commands.seal();
    }
    ctx.results.at(part.resultSlot) = std::move(result);
    return true;
}

} // namespace heisenberg::ParallelRendering
