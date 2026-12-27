#include "FrameGraph.hpp"

#include <Composition/EffectGraph/EffectManifest.hpp>

#include <bit>

#include <RenderEngine/RenderHardwareInterface/DriverApi/ProgramLibrary.hpp>
#include <Execution/JobSystem/JobSystem.hpp>

#include <algorithm>
#include <cstring>
#include <set>

namespace heisenberg::renderer {
namespace {

struct Table {
    rhi::Texture texture;
    rhi::TextureDescriptor desc;
    uint32_t slot;
    rhi::Sampler sampler;
};

struct Kernel {
    rhi::Pipeline pipeline;
    std::vector<rhi::Binding> layout;
    std::vector<Table> tables;
    size_t uniformSize = 0;
    uint64_t lastUsed = 0;
};

std::string colorProgramId(const effects::GpuProgram& program, rhi::Format output) {
    return (output == rhi::Format::RGBA32F ? "color.program32/" : "color.program16/") + program.cacheId;
}

rg::ImageContract contract(const effects::GraphImageContract& c) {
    using Transfer = effects::ColorTransfer;
    if (c.format != rhi::Format::RGBA16F && c.format != rhi::Format::RGBA32F) {
        throw std::invalid_argument("Effect requires floating point RGBA");
    }
    using Primaries = effects::ColorPrimaries;
    using Alpha = effects::AlphaMode;
    auto alpha = c.alpha == Alpha::straight        ? rg::AlphaMode::Straight
                 : c.alpha == Alpha::premultiplied ? rg::AlphaMode::Premultiplied
                 : c.alpha == Alpha::none          ? rg::AlphaMode::Opaque
                                                   : rg::AlphaMode::Unspecified;
    if (c.primaries == Primaries::aces_ap1) {
        if (c.transfer == Transfer::linear) {
            return {"ACEScg", alpha};
        }
        if (c.transfer == Transfer::acescct) {
            return {"ACEScct", alpha};
        }
    }
    if (c.primaries == Primaries::bt709) {
        if (c.transfer == Transfer::linear) {
            return {"Linear Rec.709", alpha};
        }
        if (c.transfer == Transfer::srgb) {
            return {"sRGB Encoded Rec.709 (sRGB)", alpha};
        }
        if (c.transfer == Transfer::bt1886) {
            return {"Rec.1886 Rec.709 - Display", alpha};
        }
    }
    // Preserve opaque tags for custom programs. They must never imply a conversion.
    return {
        "primaries/" + std::to_string(int(c.primaries)) + "/transfer/" + std::to_string(int(c.transfer)),
        alpha
    };
}

Table upload(rhi::DriverApi& api, const effects::GpuLut& lut) {
    const uint64_t pixels = uint64_t(lut.width) * lut.height;
    if (!pixels || !lut.depth || lut.is3D != (lut.depth > 1) || (lut.channels != 1 && lut.channels != 3) ||
        pixels > SIZE_MAX / 16 / lut.depth || lut.values.size() != pixels * lut.depth * lut.channels) {
        throw std::invalid_argument("Invalid color LUT");
    }
    auto format = lut.channels == 1 ? rhi::Format::R32F : rhi::Format::RGBA32F;
    rhi::TextureDescriptor desc{
        {lut.width, lut.height, lut.depth}, format, rhi::Usage::Sampled | rhi::Usage::CopyDst
    };
    auto data = std::make_shared<rhi::Bytes>(pixels * lut.depth * (lut.channels == 1 ? 4 : 16));
    if (lut.channels == 1) {
        std::memcpy(data->data(), lut.values.data(), data->size());
    } else {
        for (size_t i = 0; i < pixels * lut.depth; ++i) {
            const float rgba[]{lut.values[i * 3], lut.values[i * 3 + 1], lut.values[i * 3 + 2], 1.0f};
            std::memcpy(data->data() + i * sizeof(rgba), rgba, sizeof(rgba));
        }
    }
    auto texture = api.createTexture(desc);
    auto staging = api.createBuffer({data->size(), rhi::Usage::CopySrc | rhi::Usage::CopyDst});
    api.upload({staging, data});
    api.copyToTexture({staging, texture, format, {desc.size}});
    api.destroy(staging);
    auto filter = lut.linearInterpolation ? rhi::Filter::Linear : rhi::Filter::Nearest;
    return {texture, desc, lut.binding + 2, api.createSampler({filter, filter, rhi::Filter::Nearest})};
}
} // namespace

struct RenderSession::Impl {
    ThreadManager threads;
    std::unique_ptr<rhi::DriverApi> api;
    std::unique_ptr<rg::GraphExecutor> executor;
    ops::OperatorRegistry operators;
    std::map<std::string, Kernel> programs;
    std::map<std::string, JobHandle> preparing;
    std::vector<std::pair<size_t, rhi::Buffer>> uniforms;
    size_t used = 0;
    uint64_t frame = 0;
    rhi::Sampler sampler, linear;
    rhi::Texture identity;

    Stats stats, committedStats;
    size_t capacity;
    // Keep replaced handles until publication. DriverApi::cancel reopens
    // previously valid handles and discards the new reservations.
    std::map<std::string, Kernel> evicted;
    std::map<size_t, std::pair<size_t, rhi::Buffer>> replaced;
    bool recording = false;

    explicit Impl(size_t maxPrograms) : capacity(maxPrograms) {
        ops::registerBuiltInOperators(operators);
        threads.startWithApplicationJobs();
        api = std::make_unique<rhi::DriverApi>(threads, 1);
        executor = std::make_unique<rg::GraphExecutor>(*api);
    }

    ~Impl() {
        for (auto& [id, job] : preparing) {
            job.cancel();
        }
        // The application pool outlives this session. Join only our own jobs.
        for (auto& [id, job] : preparing) {
            job.get();
        }
        api->close();
        threads.shutdown();
    }

    void begin() {
        if (recording) {
            throw std::logic_error("Concurrent frames in a render session");
        }
        ++frame;
        used = 0;
        if (!api->valid(sampler.id())) {
            sampler = api->createSampler({rhi::Filter::Nearest, rhi::Filter::Nearest, rhi::Filter::Nearest});
        }
        if (!api->valid(linear.id())) {
            linear = api->createSampler({rhi::Filter::Linear, rhi::Filter::Linear, rhi::Filter::Nearest});
        }
        recording = true;
    }

    void publish() {
        committedStats = stats;
        evicted.clear();
        replaced.clear();
        recording = false;
    }

    void cancel() {
        api->cancel();
        std::erase_if(programs, [&](auto& p) { return !api->valid(p.second.pipeline.id()); });
        programs.merge(evicted);
        for (auto& [index, old] : replaced) {
            uniforms[index] = old;
        }
        replaced.clear();
        stats = committedStats;
        recording = false;
    }

    void trim() {
        // Never evict a pipeline referenced by this recording, even if a
        // complex frame temporarily exceeds the session's working set.
        while (programs.size() > capacity) {
            auto oldest =
                std::ranges::min_element(programs, {}, [](const auto& e) { return e.second.lastUsed; });
            if (oldest->second.lastUsed == frame) {
                break;
            }
            for (auto& table : oldest->second.tables) {
                api->destroy(table.texture);
                api->destroy(table.sampler);
            }
            api->destroy(oldest->second.pipeline);
            ++stats.evictions;
            evicted.insert(programs.extract(oldest));
        }
    }

    rhi::ProgramDescriptor
    colorDescriptor(const std::string& id, const effects::GpuProgram& program, rhi::Format format) {
        if (auto job = preparing.extract(id); job) {
            auto result = job.mapped().get();
            if (result.status == JobStatus::Succeeded) {
                return std::move(*std::static_pointer_cast<rhi::ProgramDescriptor>(result.output));
            }
        }
        return rhi::colorProgram(program, format);
    }

    Kernel& kernel(
        const std::string& id,
        const effects::GpuProgram* color = nullptr,
        rhi::Format format = rhi::Format::RGBA16F,
        const effects::EffectDefinition* extension = nullptr,
        std::vector<rhi::Binding> layout = {}
    ) {
        auto& k = programs[id];
        if (!api->valid(k.pipeline.id())) {
            k = {};
            auto desc = extension ? rhi::manifestProgram(
                                        extension->binary, std::move(layout), extension->uniformSize,
                                        extension->resources
                                    )
                        : color   ? colorDescriptor(id, *color, format)
                                  : rhi::imageOperatorProgram(id);
            k.layout = desc.bindings;
            if (color) {
                k.uniformSize = color->uniformData.size();
                std::set<uint32_t> slots;
                for (const auto& lut : color->textures()) {
                    if (!slots.insert(lut.binding).second) {
                        throw std::invalid_argument("Duplicate LUT slot");
                    }
                    k.tables.push_back(upload(*api, lut));
                }
            }
            auto program = api->createProgram(std::move(desc));
            k.pipeline = api->createPipeline({program});
            api->destroy(program);
            ++stats.compilations;
            stats.lutUploads += k.tables.size();
        } else {
            ++stats.hits;
        }
        k.lastUsed = frame;
        return k;
    }

    rhi::Buffer uploadBuffer(const rhi::BufferDescriptor& desc, rhi::Bytes bytes) {
        // A distinct buffer per use, including two nodes with the same shader.
        if (used == uniforms.size()) {
            uniforms.emplace_back();
        }
        auto& [capacity, buffer] = uniforms[used++];
        if (!api->valid(buffer.id()) || capacity < desc.size) {
            if (api->valid(buffer.id())) {
                replaced.emplace(used - 1, uniforms[used - 1]);
                api->destroy(buffer);
            }
            auto storage = desc;
            storage.usage =
                rhi::Usage::Uniform | rhi::Usage::Storage | rhi::Usage::CopySrc | rhi::Usage::CopyDst;
            buffer = api->createBuffer(storage);
            capacity = desc.size;
        }
        api->upload({buffer, std::make_shared<rhi::Bytes>(std::move(bytes))});
        return buffer;
    }
};

RenderSession::RenderSession(size_t capacity) : impl_(std::make_shared<Impl>(capacity)) {}

RenderSession::Stats RenderSession::stats() const {
    return impl_->stats;
}

RenderSession::~RenderSession() = default;

std::string_view RenderSession::backend() const {
    return rhi::operatorBackend();
}

const rhi::DriverCapabilities& RenderSession::capabilities() const {
    return impl_->api->capabilities();
}

size_t RenderSession::programCount() const {
    return impl_->programs.size();
}

void RenderSession::prepareColorProgram(
    std::shared_ptr<const effects::GpuProgram> program,
    std::function<void(std::function<void()>)> postToRenderThread
) {
    const auto id = colorProgramId(*program, rhi::Format::RGBA16F);
    if (impl_->programs.contains(id) || impl_->preparing.contains(id)) {
        return;
    }
    // Only compile CPU-side code here. Device objects, LUTs and current uniform
    // values still belong to the normal render-thread recording.
    JobSubmission work;
    work.category = JobCategory::Background;
    auto descriptor = std::make_shared<rhi::ProgramDescriptor>();
    work.output = descriptor;
    work.graph.emplace([program, descriptor] {
        *descriptor = rhi::colorProgram(*program, rhi::Format::RGBA16F);
    });
    work.post = std::move(postToRenderThread);
    work.onComplete = [owner = std::weak_ptr(impl_), id, program](JobResult result) {
        auto session = owner.lock();
        // A real frame may already have consumed the compiled descriptor.
        if (!session || result.status != JobStatus::Succeeded || !session->preparing.contains(id)) {
            return;
        }
        try {
            session->begin();
            session->kernel(id, program.get());
            session->trim();
            session->api->submit().wait();
            session->publish();
        } catch (...) {
            session->cancel();
            throw;
        }
    };
    impl_->preparing.emplace(id, impl_->threads.jobs().submit(std::move(work)));
}

FrameGraph::FrameGraph(RenderSession& session)
    : session_(*session.impl_), graph_(std::make_shared<rg::GraphBuilder>()) {
    request_.builder = graph_;
    session_.begin();
}

FrameGraph::~FrameGraph() {
    if (!submitted_) {
        session_.cancel();
    }
}

ops::ImageSpec FrameGraph::spec(Image h) const {
    auto& g = graph_->graph();
    auto& d = g.desc(g.index(h));
    return {std::get<rhi::TextureDescriptor>(d.spec), d.contract};
}

Image FrameGraph::input(rhi::ExternalImage external, rg::ImageContract contract) {
    auto h = graph_->import("Frame input", external.descriptor, std::move(contract));
    external_.emplace(h, std::move(external));
    return h;
}

Image FrameGraph::color(
    Image input,
    const effects::GpuProgram& program,
    rg::ImageContract target,
    rhi::Format output,
    rhi::Usage usage
) {
    auto bytes = program.uniformUpdate ? program.uniformUpdate() : program.uniformData;
    if (bytes.size() != program.uniformData.size()) {
        throw std::invalid_argument("Dynamic uniform size changed");
    }
    const auto id = colorProgramId(program, output);
    auto& kernel = session_.kernel(id, &program, output);
    if (bytes.size() != kernel.uniformSize) {
        throw std::invalid_argument("Cached uniform layout changed");
    }
    auto desc = spec(input).texture;
    desc.format = output;
    desc.usage = usage;
    auto out = graph_->create("Color output", desc, std::move(target));
    auto pass = graph_->addPass({"Color", rg::PassType::Compute, false, id, kernel.layout});
    pass.read(input, rhi::Access::ComputeRead, {}, rhi::Usage::Sampled);
    out = pass.write(out);
    std::optional<Image> uniform;
    if (!bytes.empty()) {
        rhi::BufferDescriptor d{bytes.size(), rhi::Usage::Uniform | rhi::Usage::CopyDst};
        uniform = graph_->import("Color constants", d);
        request_.inputs.emplace(
            *uniform,
            rg::ExternalBinding{session_.uploadBuffer(d, std::move(bytes)), {}, {rhi::Access::TransferWrite}}
        );
        pass.read(*uniform, rhi::Access::ComputeRead, {}, rhi::Usage::Uniform);
    }

    struct Lookup {
        Image image;
        uint32_t slot;
        rhi::Sampler sampler;
    };

    std::vector<Lookup> lookups;
    for (const auto& table : kernel.tables) {
        auto [it, fresh] = tables_.try_emplace(table.texture);
        if (fresh) {
            it->second = graph_->import("Color LUT", table.desc);
            request_.inputs.emplace(
                it->second, rg::ExternalBinding{table.texture, {}, {rhi::Access::TransferWrite}}
            );
        }
        pass.read(it->second, rhi::Access::ComputeRead, {}, rhi::Usage::Sampled);
        lookups.push_back({it->second, table.slot, table.sampler});
    }
    request_.parameters.emplace(pass.id(), rg::PassParameters{kernel.pipeline, desc.size});
    pass.record([input, out, uniform, lookups = std::move(lookups), sampler = session_.sampler](
                    const rg::PassContext& c, RenderCommandSystem::CommandBuilder& commands
                ) {
        using enum rhi::Access;
        rhi::DescriptorSet bindings{
            {0, rhi::ImageBinding{c.view(input, ComputeRead), sampler}},
            {1, rhi::ImageBinding{c.view(out, ComputeWrite)}}
        };
        if (uniform) {
            bindings.push_back({2, c.buffer(*uniform, ComputeRead)});
        }
        for (auto& lut : lookups) {
            bindings.push_back({lut.slot, rhi::ImageBinding{c.view(lut.image, ComputeRead), lut.sampler}});
        }
        commands.dispatch(c.pipeline(), c.extent(), std::move(bindings), {});
    });
    return out;
}

namespace {
bool sameFormat(const ops::ImageSpec& a, const ops::ImageSpec& b) {
    const auto& x = a.texture.size;
    const auto& y = b.texture.size;
    return a.contract == b.contract && a.texture.format == b.texture.format && x.width == y.width &&
           x.height == y.height && x.depth == y.depth;
}
} // namespace

void EffectRuntime::setImage(media::ImageFormat format, effects::GraphImageContract semantics) {
    auto layout = media::imageFormatToPixelLayout(format.format);
    using enum media::PixelLayout;
    if (format.width <= 0 || format.height <= 0 ||
        !((layout == R16G16B16A16_SFLOAT && semantics.format == rhi::Format::RGBA16F) ||
          (layout == R32G32B32A32_SFLOAT && semantics.format == rhi::Format::RGBA32F))) {
        throw std::invalid_argument("Invalid declared video format");
    }
    declaredInput = ops::ImageSpec{
        {{uint32_t(format.width), uint32_t(format.height), 1}, semantics.format}, contract(semantics)
    };
}

std::optional<ops::ImageSpec> EffectRuntime::port(effects::NodePin pin, bool output) const {
    auto& ports = output ? report_->outputs : report_->inputs;
    auto it = ports.find({pin.nodeId, pin.pinIndex});
    if (it == ports.end()) {
        return {};
    }
    return it->second;
}

std::shared_ptr<const rhi::Bytes> EffectRuntime::readback(effects::EffectNodeId id) const {
    auto it = report_->results.find(id);
    if (it == report_->results.end()) {
        return {};
    }
    report_->ready.wait();
    return it->second;
}

bool EffectRuntime::histogramBins(effects::EffectNodeId id, std::array<uint32_t, 256>& bins) const {
    auto data = readback(id);
    if (!data || data->size() != sizeof(bins)) {
        return false;
    }
    std::memcpy(bins.data(), data->data(), sizeof(bins));
    return true;
}

void FrameGraph::setExternalInput(effects::EffectNodeId node, uint32_t index, Image image) {
    spec(image);
    extras_[{node, index}] = image;
}

Image FrameGraph::copy(Image image) {
    auto target = spec(image);
    if (!rhi::has(target.texture.usage, rhi::Usage::Sampled) ||
        (target.texture.format != rhi::Format::RGBA16F && target.texture.format != rhi::Format::RGBA32F)) {
        throw std::invalid_argument("Copy requires sampled floating point RGBA");
    }
    target.texture.usage = rhi::Usage::Sampled | rhi::Usage::Storage;
    return expansion().compute(
        "Pass through", target.texture.format == rhi::Format::RGBA32F ? "image.copy32" : "image.copy16",
        {image}, target, {}
    );
}

Image FrameGraph::identityLut() {
    if (identity_) {
        return *identity_;
    }
    auto& api = *session_.api;
    rhi::TextureDescriptor desc{
        {512, 512, 1}, rhi::Format::RGBA16F, rhi::Usage::Storage | rhi::Usage::Sampled | rhi::Usage::CopyDst
    };
    if (!api.valid(session_.identity.id())) {
        auto data = std::make_shared<rhi::Bytes>(512 * 512 * 8);
        // 64 blue slices tiled 8 by 8, with the original truncated half mantissa.
        auto half = [](uint32_t component) -> uint16_t {
            if (!component) {
                return 0;
            }
            return uint16_t((std::bit_cast<uint32_t>(float(component) / 63.f) >> 13) - (112u << 10));
        };
        for (uint32_t y = 0; y < 512; ++y) {
            for (uint32_t x = 0; x < 512; ++x) {
                const uint16_t pixel[]{half(x % 64), half(y % 64), half(y / 64 * 8 + x / 64), 0x3c00};
                std::memcpy(data->data() + 8 * (512 * y + x), pixel, 8);
            }
        }
        auto staging = api.createBuffer({data->size(), rhi::Usage::CopySrc | rhi::Usage::CopyDst});
        session_.identity = api.createTexture(desc);
        api.upload({staging, data});
        api.copyToTexture({staging, session_.identity, desc.format, {desc.size}});
        api.destroy(staging);
    }
    auto space = contract(effects::kWorkingImageContract);
    identity_ = graph_->import("Identity LUT", desc, space);
    request_.inputs.emplace(
        *identity_, rg::ExternalBinding{session_.identity, space, {rhi::Access::TransferWrite}}
    );
    return *identity_;
}

ops::Images
FrameGraph::extension(const effects::EffectNodeDesc& node, ops::Images inputs, EffectRuntime* runtime) {
    using Mode = effects::ImageBinding;
    using enum rhi::BindingType;
    using enum rhi::Access;
    auto& d = *node.extension;
    if (!d.accepts(node.parameter)) {
        throw std::invalid_argument("Invalid prepared parameters");
    }
    auto target = spec(inputs.front());
    auto modes = d.inputs;
    modes.insert(modes.end(), d.extras.begin(), d.extras.end());
    std::vector<rhi::Binding> layout;
    for (auto mode : modes) {
        layout.push_back({uint32_t(layout.size()), mode == Mode::Storage ? StorageImage : CombinedSampler});
    }
    if (d.readbackSize) {
        layout.push_back({d.readbackSlot, StorageBuffer});
    } else {
        for (int32_t i = 0; i < d.outputs; ++i) {
            layout.push_back({uint32_t(layout.size()), StorageImage});
        }
    }
    if (d.uniformSize) {
        layout.push_back({uint32_t(layout.size()), UniformBuffer});
    }
    const auto key = "manifest/" + std::to_string(d.revision) + "/" + d.id;
    auto& kernel = session_.kernel(key, nullptr, target.texture.format, &d, std::move(layout));
    if (d.resize) {
        auto dimension = [&](const char* name, uint32_t fallback) {
            if (!node.parameter.contains(name)) {
                return fallback;
            }
            auto n = std::get<int32_t>(node.parameter.at(name));
            if (n <= 0) {
                throw std::invalid_argument("Invalid effect output size");
            }
            return uint32_t(n);
        };
        target.texture.size.width = dimension("width", target.texture.size.width);
        target.texture.size.height = dimension("height", target.texture.size.height);
    }
    target.texture.usage = rhi::Usage::Storage | rhi::Usage::Sampled;
    if (node.outputContract) {
        target.contract = contract(*node.outputContract);
        target.texture.format = node.outputContract->format;
    }
    for (auto direction : d.directions) {
        auto reads = inputs;
        for (uint32_t i = 0; i < d.extras.size(); ++i) {
            auto it = extras_.find({node.id, i});
            if (it != extras_.end()) {
                reads.push_back(it->second);
            } else if (i == 0 && d.identityLut) {
                reads.push_back(identityLut());
            } else {
                throw std::invalid_argument("Missing auxiliary image for " + d.id);
            }
            auto aux = spec(reads.back());
            if ((d.width && d.width != aux.texture.size.width) ||
                (d.height && d.height != aux.texture.size.height) ||
                aux.contract != spec(inputs.front()).contract ||
                aux.texture.format != spec(inputs.front()).texture.format) {
                throw std::invalid_argument("Incompatible auxiliary image");
            }
        }
        for (size_t i = 0; i < reads.size(); ++i) {
            if (modes.at(i) == Mode::Storage &&
                !rhi::has(spec(reads[i]).texture.usage, rhi::Usage::Storage)) {
                reads[i] = copy(reads[i]);
            }
        }

        auto pass = graph_->addPass({d.name, rg::PassType::Compute, d.readbackSize != 0, key, kernel.layout});
        std::vector<rhi::Sampler> samplers;
        for (size_t i = 0; i < reads.size(); ++i) {
            auto mode = modes[i];
            pass.read(
                reads[i], ComputeRead, {}, mode == Mode::Storage ? rhi::Usage::Storage : rhi::Usage::Sampled
            );
            samplers.push_back(
                mode == Mode::Storage  ? rhi::Sampler{}
                : mode == Mode::Linear ? session_.linear
                                       : session_.sampler
            );
        }
        ops::Images outputs;
        std::optional<Image> constants, storage;
        if (d.readbackSize) {
            rhi::BufferDescriptor desc{
                d.readbackSize, rhi::Usage::Storage | rhi::Usage::CopySrc | rhi::Usage::CopyDst
            };
            if (d.readbackSize > session_.api->capabilities().maxStorageRange) {
                throw std::invalid_argument("Analysis buffer exceeds device limit");
            }
            rhi::Bytes bytes(d.readbackSize);
            if (runtime && !d.clear) {
                auto previous = runtime->readback(node.id);
                if (previous && previous->size() == bytes.size()) {
                    bytes = *previous;
                }
            }
            auto buffer = session_.uploadBuffer(desc, std::move(bytes));
            auto base = graph_->import("Analysis", desc);
            request_.inputs.emplace(base, rg::ExternalBinding{buffer, {}, {TransferWrite}});
            storage = pass.readWrite(base);
            if (runtime) {
                auto result = std::make_shared<rhi::Bytes>();
                pending_.back().report.results.emplace(node.id, result);
                request_.readbacks.push_back({buffer, result, d.readbackSize});
            }
        } else {
            for (int32_t i = 0; i < d.outputs; ++i) {
                outputs.push_back(pass.write(graph_->create(d.name, target.texture, target.contract)));
            }
        }
        if (d.uniformSize) {
            rhi::BufferDescriptor desc{d.uniformSize, rhi::Usage::Uniform | rhi::Usage::CopyDst};
            constants = graph_->import("Effect constants", desc);
            request_.inputs.emplace(
                *constants,
                rg::ExternalBinding{
                    session_.uploadBuffer(desc, d.pack(node.parameter, direction)), {}, {TransferWrite}
                }
            );
            pass.read(*constants, ComputeRead, {}, rhi::Usage::Uniform);
        }
        request_.parameters.emplace(pass.id(), rg::PassParameters{kernel.pipeline, target.texture.size});
        pass.record([reads, outputs, samplers, constants, storage, slot = d.readbackSlot](
                        const rg::PassContext& c, RenderCommandSystem::CommandBuilder& commands
                    ) {
            rhi::DescriptorSet set;
            for (uint32_t i = 0; i < reads.size(); ++i) {
                set.push_back(
                    {i, rhi::ImageBinding{c.view(reads[i], rhi::Access::ComputeRead), samplers[i]}}
                );
            }
            for (auto image : outputs) {
                set.push_back(
                    {uint32_t(set.size()), rhi::ImageBinding{c.view(image, rhi::Access::ComputeWrite)}}
                );
            }
            if (storage) {
                set.push_back({slot, c.buffer(*storage, rhi::Access::ComputeReadWrite)});
            }
            if (constants) {
                set.push_back({uint32_t(set.size()), c.buffer(*constants, rhi::Access::ComputeRead)});
            }
            commands.dispatch(c.pipeline(), c.extent(), std::move(set), {});
        });
        if (!d.readbackSize) {
            inputs = std::move(outputs);
        }
    }
    return inputs;
}

Image FrameGraph::effects(
    Image source,
    const effects::EffectGraph& document,
    const Conversion& convert,
    EffectRuntime* runtime
) {
    using namespace heisenberg::effects;
    if (document.nodes().empty()) {
        return source;
    }
    std::string error;
    if (!document.validate(&error)) {
        throw std::invalid_argument(error);
    }
    const auto actual = spec(source);
    if (runtime && runtime->declaredInput && !sameFormat(actual, *runtime->declaredInput)) {
        throw std::invalid_argument("External image differs from declared input");
    }
    auto required = document.node(kEffectInputNodeId)->outputContract.value_or(kWorkingImageContract);
    if (actual.texture.format != required.format || actual.contract != contract(required)) {
        throw std::invalid_argument("Effect graph input contract mismatch");
    }

    std::map<EffectNodeId, const EffectNodeDesc*> nodes;
    std::map<EffectNodeId, std::map<int, NodePin>> links;
    std::map<EffectNodeId, ops::Images> resolved{{kEffectInputNodeId, {source}}};
    for (const auto& node : document.nodes()) {
        nodes.emplace(node.id, &node);
    }
    for (auto& edge : document.edges()) {
        links[edge.input.nodeId][edge.input.pinIndex] = edge.output;
    }
    if (runtime) {
        pending_.push_back({runtime->report_});
        pending_.back().report.outputs[{kEffectInputNodeId, 0}] = actual;
    }
    const auto adapt = [&](Image image, const rg::ImageContract& target) {
        auto input = spec(image).contract;
        if (input == target) {
            return image;
        }
        if (!convert || input.alpha != target.alpha) {
            throw std::invalid_argument("Effect input contract mismatch");
        }
        auto program = convert(input.colorSpace, target.colorSpace);
        if (!program) {
            throw std::invalid_argument("Missing effect color conversion");
        }
        return color(image, *program, target);
    };
    std::function<const ops::Images&(EffectNodeId)> visit = [&](EffectNodeId id) -> const ops::Images& {
        if (auto it = resolved.find(id); it != resolved.end()) {
            return it->second;
        }
        ops::Images reads;
        for (auto [pin, from] : links.at(id)) {
            auto input = visit(from.nodeId).at(from.pinIndex);
            reads.push_back(input);
            if (runtime) {
                pending_.back().report.inputs[{id, pin}] = spec(input);
            }
        }
        const auto* original = nodes.at(id);
        std::optional<EffectNodeDesc> sampled;
        if (runtime && runtime->prepare && original->active() && !original->program &&
            id != kEffectOutputNodeId) {
            sampled = *original;
            runtime->prepare(id, runtime->time, sampled->parameter);
        }
        const auto& node = sampled ? *sampled : *original;
        ops::Images result;
        if (id == kEffectOutputNodeId) {
            auto expected = node.inputContract.value_or(kWorkingImageContract);
            if (spec(reads.front()).texture.format != expected.format) {
                throw std::invalid_argument("Effect graph output format mismatch");
            }
            result = {adapt(reads.front(), contract(expected))};
        } else if (!node.active()) {
            result = reads;
        } else if (node.program || node.extension) {
            auto expected = node.inputContract.value_or(kWorkingImageContract);
            for (auto image : reads) {
                if (spec(image).contract != contract(expected) ||
                    spec(image).texture.format != expected.format) {
                    throw std::invalid_argument("Program input contract mismatch");
                }
            }
            if (node.program) {
                result = {color(
                    reads.front(), *node.program, contract(*node.outputContract), node.outputContract->format
                )};
            } else {
                result = extension(node, std::move(reads), runtime);
            }
        } else {
            ops::PreparationContext context;
            context.capabilities = &session_.api->capabilities();
            if (runtime) {
                context.time = runtime->time;
            }
            context.allowBypass = !document.projectV1();
            auto frame = session_.operators.prepare(toOperator(node), context);
            auto& op = session_.operators.find(frame.id);
            if (frame.bypass && reads.size() == 1 && !node.inputContract && !node.outputContract) {
                result = reads;
            } else if (
                document.projectV1() && !node.inputContract && !node.outputContract &&
                (frame.id == "color.contrast" || frame.id == "color.saturation")
            ) {
                // Untagged v1 project graphs applied the log math to the stored numbers.
                const float amount = float(std::get<double>(frame.parameters.begin()->second));
                auto output = spec(reads.front());
                output.texture.usage = rhi::Usage::Sampled | rhi::Usage::Storage;
                result = {expansion().compute(
                    frame.id, frame.program, reads, output, std::as_bytes(std::span{&amount, 1})
                )};
            } else {
                auto specs = op.resolve(frame, spec(reads.front()));
                if (reads.size() != specs.inputs.size()) {
                    throw std::invalid_argument("Effect port count mismatch");
                }
                for (size_t i = 0; i < reads.size(); ++i) {
                    reads[i] = adapt(reads[i], specs.inputs[i].contract);
                }
                result = op.expand(frame, {*graph_, request_.parameters, std::move(reads), specs.outputs});
            }
        }
        if (runtime) {
            for (int32_t i = 0; i < int32_t(result.size()); ++i) {
                pending_.back().report.outputs[{id, i}] = spec(result[i]);
            }
        }
        return resolved.emplace(id, std::move(result)).first->second;
    };
    auto out = visit(kEffectOutputNodeId).front();
    if (runtime && runtime->onFormatChanged) {
        auto prior = runtime->port({kEffectOutputNodeId, 0}, true);
        if (!prior || !sameFormat(*prior, spec(out))) {
            runtime->onFormatChanged(spec(out));
        }
    }
    return out;
}

rhi::Completion FrameGraph::submitTo(Image output, rhi::ExternalImage target) {
    if (submitted_) {
        throw std::logic_error("Frame graph was already submitted");
    }
    if (graph_->graph().desc(graph_->graph().index(output)).source != rg::Source::Transient) {
        output = copy(output);
    }
    auto base = graph_->externalOutput(output);
    external_.emplace(base, std::move(target));
    return submit();
}

rhi::Completion FrameGraph::submitAlias(Image output) {
    if (submitted_ || !external_.contains(output)) {
        throw std::invalid_argument("Pass through requires an imported image");
    }
    graph_->output(output);
    return submit();
}

rhi::Completion FrameGraph::submit() {
    for (const auto& pass : graph_->graph().passes()) {
        auto& params = request_.parameters.at(pass.id);
        if (!params.pipeline) {
            params.pipeline = session_.kernel(pass.descriptor.program).pipeline;
        }
    }
    session_.trim();
    auto point = session_.executor->executeExternal(request_, std::move(external_));
    submitted_ = true;
    session_.publish();
    for (auto& p : pending_) {
        if (auto destination = p.destination.lock()) {
            p.report.ready = point;
            *destination = std::move(p.report);
        }
    }
    return point;
}

void FrameGraph::renderTo(Image output, rhi::ExternalImage target, const std::function<bool()>& cancelled) {
    auto point = submitTo(output, std::move(target));
    // A cancellation cannot shorten the lifetime of any borrowed image.
    bool stop = false;
    if (cancelled) {
        try {
            do {
                if (cancelled()) {
                    stop = true;
                }
            } while (point.done.wait_for(std::chrono::milliseconds(2)) != std::future_status::ready);
        } catch (...) {
            point.wait();
            throw;
        }
    }
    point.wait();
    if (stop || (cancelled && cancelled())) {
        throw std::runtime_error("Cancelled");
    }
}

} // namespace heisenberg::renderer
