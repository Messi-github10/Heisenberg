#include "ImageOperator.hpp"

#include <Resources/Pool/TexturePool.hpp>

#include <algorithm>
#include <stdexcept>

namespace heisenberg::ImageOperatorSystem {

PreparedOperator ImageOperator::prepare(const OperatorInstance& instance, PreparationContext context) const {
    const auto& d = definition();
    if (instance.id != d.id || instance.version != d.version) {
        throw std::invalid_argument("Operator identity or version mismatch: " + instance.id);
    }
    auto values = normalizeParameters(d, instance.parameters);
    const bool bypass = context.allowBypass && d.supportsBypass && isBypass(values);
    auto selected = program(values, context);
    return {d, std::move(values), bypass, context.quality, std::move(selected), context.time};
}

ResolvedRequirements ImageOperator::resolve(const PreparedOperator& frame, const ImageSpec& reference) const {
    return requirements(frame).resolve(reference);
}

namespace {
ImageSpec image(const rg::DependencyGraph& graph, rg::GraphResourceHandle handle) {
    const auto& d = graph.desc(graph.index(handle));
    if (d.type() != rg::ResourceType::Image) {
        throw std::invalid_argument("Expected an image input");
    }
    return {std::get<hw::TextureDescriptor>(d.spec), d.contract};
}

bool matches(const ImageSpec& actual, const ImageSpec& required) {
    const auto& a = actual.texture;
    const auto& b = required.texture;
    return actual.contract == required.contract && a.format == b.format && a.size.width == b.size.width &&
           a.size.height == b.size.height && a.size.depth == b.size.depth && a.levels == b.levels &&
           hw::has(a.usage, b.usage);
}
} // namespace

Images ImageOperator::expand(const PreparedOperator& frame, const ExpansionContext& c) const {
    const auto& d = definition();
    if (frame.id != d.id || frame.version != d.version) {
        throw std::invalid_argument("Prepared frame belongs to another operator");
    }
    const auto req = requirements(frame);
    const auto count = [&](PortDirection direction) {
        return size_t(std::ranges::count(d.ports, direction, &OperatorPort::direction));
    };
    if (req.temporalInputs.size() != count(PortDirection::Input) || c.outputs.empty() ||
        c.outputs.size() != count(PortDirection::Output)) {
        throw std::invalid_argument(d.id + ": port count mismatch");
    }

    const auto& graph = c.graph.graph();
    const auto reference = c.inputs.empty() ? c.outputs.front() : image(graph, c.inputs.front());
    // A true identity never samples the input. It also needs no working-space
    // conversion, even for an imported image with only sampled usage.
    if (frame.bypass && c.inputs.size() == 1 && c.outputs.size() == 1 && req.temporalInputs.size() == 1 &&
        req.temporalInputs[0].firstFrameOffset == 0 && req.temporalInputs[0].lastFrameOffset == 0 &&
        reference.contract == c.outputs.front().contract &&
        rg::gpu::TexturePool::compatible(reference.texture, c.outputs.front().texture)) {
        return c.inputs;
    }
    const auto specs = resolve(frame, reference);
    if (specs.inputs.size() != req.temporalInputs.size() || specs.outputs.size() != c.outputs.size()) {
        throw std::invalid_argument(d.id + ": invalid resolved port requirements");
    }

    // Validate the entire window before adding any pass or transient resource.
    size_t index = 0;
    for (size_t port = 0; port < specs.inputs.size(); ++port) {
        const auto& interval = req.temporalInputs[port];
        const auto frames = int64_t(interval.lastFrameOffset) - interval.firstFrameOffset + 1;
        if (frames <= 0 || size_t(frames) > c.inputs.size() - index) {
            throw std::invalid_argument(d.id + ": missing input frame");
        }
        for (int64_t i = 0; i < frames; ++i) {
            if (!matches(image(graph, c.inputs[index++]), specs.inputs[port])) {
                throw std::invalid_argument(d.id + ": incompatible input image");
            }
        }
    }
    if (index != c.inputs.size()) {
        throw std::invalid_argument(d.id + ": unexpected input frame");
    }
    for (size_t i = 0; i < c.outputs.size(); ++i) {
        const auto& out = c.outputs[i];
        rg::gpu::TexturePool::bytes(out.texture);
        if (!matches(out, specs.outputs[i])) {
            throw std::invalid_argument(d.id + ": incompatible output image");
        }
    }
    auto result = build(frame, c);
    if (result.size() != c.outputs.size()) {
        throw std::logic_error(d.id + ": missing output");
    }
    return result;
}

rg::GraphResourceHandle ExpansionContext::compute(
    std::string name,
    const std::string& program,
    const Images& reads,
    const ImageSpec& target,
    std::span<const std::byte> constants
) const {
    std::vector<hw::Binding> layout;
    for (uint32_t i = 0; i < reads.size(); ++i) {
        layout.push_back({i, hw::BindingType::SampledImage});
    }
    layout.push_back({uint32_t(reads.size()), hw::BindingType::StorageImage});

    if (parameters.contains(rg::PassId(graph.graph().passes().size()))) {
        throw std::invalid_argument("Pass parameters already exist for " + name);
    }
    auto output = graph.create(name + ".Output", target.texture, target.contract);
    auto pass = graph.addPass(
        {std::move(name), rg::PassType::Compute, false, program, std::move(layout),
         uint32_t(constants.size())}
    );
    for (auto input : reads) {
        pass.read(input, hw::Access::ComputeRead, {}, hw::Usage::Sampled);
    }
    output = pass.write(output);
    parameters.emplace(
        pass.id(), rg::PassParameters{{}, target.texture.size, {constants.begin(), constants.end()}}
    );
    pass.record([reads,
                 output](const rg::PassContext& context, RenderCommandSystem::CommandBuilder& commands) {
        hw::DescriptorSet bindings;
        for (uint32_t i = 0; i < reads.size(); ++i) {
            bindings.push_back({i, hw::ImageBinding{context.view(reads[i], hw::Access::ComputeRead)}});
        }
        bindings.push_back(
            {uint32_t(reads.size()), hw::ImageBinding{context.view(output, hw::Access::ComputeWrite)}}
        );
        commands.dispatch(context.pipeline(), context.extent(), std::move(bindings), context.parameters());
    });
    return output;
}

} // namespace heisenberg::ImageOperatorSystem
