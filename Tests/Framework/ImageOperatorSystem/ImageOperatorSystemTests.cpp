#include <RenderEngine/ImageOperatorSystem/OperatorRegistry/OperatorRegistry.hpp>
#include <RenderEngine/RenderGraph/GraphCompiler/GraphPlanCache.hpp>
#include <RenderEngine/RenderGraph/GraphExecutor/PassContext.hpp>
#include <RenderEngine/RenderHardwareInterface/Handle/HandleAllocator.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/TextureDescriptor.hpp>
#include <RenderEngine/RenderCommandSystem/CommandList/CommandList.hpp>
#include <gtest/gtest.h>
#include <limits>
#include <cstring>

#ifdef VK_VERSION_1_0
#error Native headers leaked into ImageOperatorSystem
#endif

namespace ios = heisenberg::ImageOperatorSystem;
namespace rg = heisenberg::RenderGraph;
namespace hw = heisenberg::RenderHardwareInterface;
namespace rc = heisenberg::RenderCommandSystem;

namespace heisenberg::RenderHardwareInterface {
struct OfflineRecordingFixture {
    static std::pair<Texture, View> createTextureAndView(HandleAllocator& handles, TextureDescriptor desc) {
        auto texture = handles.reserve<Kind::Texture>("test texture");
        handles.describe({texture.id(), desc});
        auto view = handles.reserve<Kind::View>("test view");
        handles.describe({view.id(), ViewInfo{texture, desc, 0, desc.levels}});
        return {texture, view};
    }
    static Pipeline createPipeline(HandleAllocator& handles, std::vector<Binding> bindings, uint32_t bytes) {
        auto pipeline = handles.reserve<Kind::Pipeline>("test pipeline");
        handles.describe({pipeline.id(), ComputeLayout{std::move(bindings), {8,8,1}, bytes}});
        return pipeline;
    }
};
}

namespace heisenberg::RenderGraph {
struct OfflineRecordingFixture {
    static std::vector<RenderCommandSystem::CommandList> record(
        std::shared_ptr<const GraphBuilder> builder, GraphPlan plan,
        const std::map<PassId, PassParameters>& parameters) {
        auto handles = std::make_shared<RenderHardwareInterface::HandleAllocator>();
        auto resources = std::make_shared<GraphResources>(builder, plan, ExternalBindings{});
        for (NodeId node = 0; node < builder->graph().nodes().size(); ++node) {
            const auto& desc = builder->graph().desc(node);
            if (desc.type() != ResourceType::Image) continue;
            auto [texture, view] = RenderHardwareInterface::OfflineRecordingFixture::createTextureAndView(
                *handles, std::get<RenderHardwareInterface::TextureDescriptor>(desc.spec));
            resources->views_.emplace(std::pair{node, Range{0,1}}, view);
        }
        std::vector<RenderCommandSystem::CommandList> lists;
        for (const auto& pass : plan->order) {
            auto pipeline = RenderHardwareInterface::OfflineRecordingFixture::createPipeline(
                *handles, pass.descriptor.layout, pass.descriptor.parameterBytes);
            auto params = parameters.at(pass.id);
            EXPECT_EQ(params.bytes.size(), pass.descriptor.parameterBytes);
            params.pipeline = pipeline;
            PassContext context(*resources, pass, params);
            RenderCommandSystem::CommandList list;
            RenderHardwareInterface::DriverCapabilities caps;
            caps.maxGroups = {65535,65535,65535};
            caps.maxLocalSize = {1024,1024,64};
            caps.maxInvocations = 1024;
            caps.maxPushConstantBytes = 256;
            RenderCommandSystem::CommandBuilder commands(list, handles, caps);
            builder->recorder(pass.id)(context, commands);
            list.seal();
            lists.push_back(std::move(list));
        }
        return lists;
    }
};
}

namespace {
struct ImageOperatorSystem : testing::Test {
    ios::OperatorRegistry registry;
    std::shared_ptr<rg::GraphBuilder> builder = std::make_shared<rg::GraphBuilder>();
    std::map<rg::PassId, rg::PassParameters> parameters;
    ios::ImageSpec spec{{{127, 95, 1}, hw::Format::RGBA16F}, {"ACEScg", rg::AlphaMode::Straight}};

    void SetUp() override { ios::registerBuiltInOperators(registry); }
    rg::GraphResourceHandle input() {
        return builder->import("input", spec.texture, spec.contract);
    }
    rg::GraphResourceHandle expand(const ios::PreparedOperator& p, ios::Images inputs) {
        return registry.find(p.id, p.version).expand(p, {*builder, parameters, std::move(inputs), {spec}}).at(0);
    }
    rg::GraphPlan compile(rg::GraphResourceHandle output) {
        builder->output(output);
        return rg::GraphCompiler::compile(builder->graph());
    }
};

const rc::DispatchCommand& dispatch(const rc::CommandList& list) {
    return std::get<rc::DispatchCommand>(list.storage().commands().front());
}

template<class T>
T constants(const rc::CommandList& list) {
    auto bytes = list.storage().parameters(dispatch(list).constants);
    T value{};
    EXPECT_EQ(bytes.size(), sizeof(T));
    if (bytes.size() == sizeof(T)) std::memcpy(&value, bytes.data(), bytes.size());
    return value;
}

TEST_F(ImageOperatorSystem, RegistryAndIndependentInstances) {
    EXPECT_EQ(registry.definitions().size(), 6u);
    auto filters = registry.definitions(ios::OperatorCategory::Filter);
    ASSERT_EQ(filters.size(), 1u);
    EXPECT_EQ(filters.front().get().id, "filter.gaussian_blur");
    EXPECT_THROW(ios::registerBuiltInOperators(registry), std::invalid_argument);
    EXPECT_THROW(registry.find("absent"), std::out_of_range);
    EXPECT_THROW(registry.create("color.exposure", 2), std::out_of_range);
    auto instance = registry.create("color.exposure");
    instance.parameters["ev"] = int64_t(2);
    auto frame = registry.prepare(instance);
    instance.parameters["ev"] = 3.0;
    EXPECT_EQ(std::get<double>(frame.parameters.at("ev")), 2.0);
    EXPECT_TRUE(registry.prepare(registry.create("color.exposure")).bypass);
}

TEST_F(ImageOperatorSystem, RejectsInvalidParameters) {
    for (double ev : {33.0, -33.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()})
        EXPECT_THROW(registry.prepare({"color.exposure", 1, {{"ev", ev}}}), std::invalid_argument);
    EXPECT_THROW(registry.prepare({"color.exposure", 1, {{"unexpected", 0.0}}}), std::invalid_argument);
    EXPECT_THROW(registry.prepare({"filter.gaussian_blur", 1, {{"radius", 1.0}}}), std::invalid_argument);
    EXPECT_THROW(registry.prepare({"filter.gaussian_blur", 1, {{"radius", int64_t(33)}}}), std::invalid_argument);
    EXPECT_THROW(registry.prepare({"filter.gaussian_blur", 1, {{"sigma", -1.0}}}), std::invalid_argument);
    EXPECT_THROW(registry.prepare({"blend.normal", 1, {{"opacity", 1.1}}}), std::invalid_argument);
}

TEST_F(ImageOperatorSystem, ExposureRecordsOneDispatchWithFrameParameters) {
    auto frame = registry.prepare({"color.exposure", 1, {{"ev", 1.5}}});
    auto plan = compile(expand(frame, {input()}));
    ASSERT_EQ(plan->order.size(), 1u);
    const auto& pass = plan->order.front();
    EXPECT_EQ(pass.descriptor.program, "color.exposure");
    ASSERT_EQ(pass.accesses.size(), 2u);
    EXPECT_EQ(pass.accesses.front().usage, hw::Usage::Sampled);
    EXPECT_EQ(pass.accesses.back().usage, hw::Usage::Storage);
    auto lists = rg::OfflineRecordingFixture::record(builder, plan, parameters);
    ASSERT_EQ(lists.front().size(), 1u);
    EXPECT_FLOAT_EQ(constants<float>(lists.front()), 1.5f);
    EXPECT_EQ(dispatch(lists.front()).groups.x, 16u);
    EXPECT_EQ(dispatch(lists.front()).groups.y, 12u);
}

TEST_F(ImageOperatorSystem, ChainExportsOnlyFinalOutputAndRecordsBothBlurDirections) {
    auto exposed = expand(registry.prepare({"color.exposure", 1, {{"ev", -1.0}}}), {input()});
    auto frame = registry.prepare({"filter.gaussian_blur", 1, {{"radius", int64_t(4)}, {"sigma", 1.25}}});
    auto output = expand(frame, {exposed});
    EXPECT_TRUE(builder->graph().outputs().empty());
    auto plan = compile(output);
    ASSERT_EQ(plan->outputs.size(), 1u);
    EXPECT_EQ(plan->outputs.front(), builder->graph().index(output));
    ASSERT_EQ(plan->order.size(), 3u);
    auto lists = rg::OfflineRecordingFixture::record(builder, plan, parameters);
    struct Blur { int32_t x, y, radius; float sigma; };
    for (int i : {1, 2}) {
        const auto& pass = plan->order[i];
        EXPECT_EQ(pass.descriptor.program, "filter.gaussian_blur");
        EXPECT_TRUE(pass.predecessors.contains(plan->order[i-1].id));
        EXPECT_EQ(pass.accesses.front().node, plan->order[i-1].accesses.back().node);
        ASSERT_EQ(lists[i].size(), 1u);
        const auto blur = constants<Blur>(lists[i]);
        EXPECT_EQ(blur.x, i == 1);
        EXPECT_EQ(blur.y, i == 2);
        EXPECT_EQ(blur.radius, 4);
        EXPECT_FLOAT_EQ(blur.sigma, 1.25f);
    }
}

TEST_F(ImageOperatorSystem, BypassPreservesOnlyCompatibleImages) {
    auto source = input();
    for (auto id : {"filter.gaussian_blur", "color.exposure"})
        EXPECT_EQ(expand(registry.prepare({id}), {source}), source);
    EXPECT_TRUE(builder->graph().passes().empty());
    EXPECT_TRUE(parameters.empty());
    auto blur = registry.prepare({"filter.gaussian_blur"});
    spec.contract.alpha = rg::AlphaMode::Premultiplied;
    EXPECT_THROW(expand(blur, {source}), std::invalid_argument);
    spec.contract.alpha = rg::AlphaMode::Straight;
    spec.texture.size.width++;
    EXPECT_THROW(expand(blur, {source}), std::invalid_argument);
    spec.texture.size.width--;
    spec.texture.usage = spec.texture.usage | hw::Usage::CopySrc;
    EXPECT_NE(expand(blur, {source}), source);
    EXPECT_EQ(builder->graph().passes().size(), 2u);
}

TEST_F(ImageOperatorSystem, ReportsWorkingSpaceAndSamplingRegion) {
    auto frame = registry.prepare({"filter.gaussian_blur", 1, {{"radius", int64_t(16)}}});
    const auto& op = registry.find(frame.id);
    auto req = op.requirements(frame);
    spec.contract.colorSpace = "ACEScct";
    auto resolved = op.resolve(frame, spec);
    EXPECT_EQ(resolved.inputs.front().contract.colorSpace, "ACEScg");
    EXPECT_EQ(resolved.outputs.front().contract.colorSpace, "ACEScg");
    EXPECT_EQ(resolved.outputs.front().texture.format, spec.texture.format);
    EXPECT_THROW(expand(frame, {input()}), std::invalid_argument);
    EXPECT_EQ(ios::requiredInputRegion({100,100,512,512}, req.region, 8192,8192), (ios::ImageRegion{84,84,544,544}));
    EXPECT_EQ(ios::requiredInputRegion({0,0,32,32}, req.region, 8192,8192), (ios::ImageRegion{0,0,48,48}));
    EXPECT_EQ(ios::requiredInputRegion({8192,0,1,1}, req.region, 8192,8192), ios::ImageRegion{});
}

TEST_F(ImageOperatorSystem, BlendValidatesInputsBeforeChangingGraph) {
    const auto a = input(), b = input();
    auto blend = registry.prepare({"blend.normal", 1, {{"opacity", 0.5}}});
    EXPECT_THROW(expand(blend, {a}), std::invalid_argument);
    EXPECT_THROW(expand(blend, {a,b,b}), std::invalid_argument);
    rg::GraphBuilder foreign;
    EXPECT_THROW(expand(blend, {a,foreign.import("foreign",spec.texture)}), std::invalid_argument);
    auto buffer = builder->import("buffer", hw::BufferDescriptor{16, hw::Usage::Storage});
    EXPECT_THROW(expand(blend, {a,buffer}), std::invalid_argument);
    EXPECT_TRUE(builder->graph().passes().empty());
    EXPECT_TRUE(parameters.empty());
    auto plan = compile(expand(blend, {a,b}));
    ASSERT_EQ(plan->order.size(), 1u);
    const auto& accesses = plan->order.front().accesses;
    ASSERT_EQ(accesses.size(), 3u);
    EXPECT_EQ(accesses[0].node, builder->graph().index(a));
    EXPECT_EQ(accesses[1].node, builder->graph().index(b));
    auto lists = rg::OfflineRecordingFixture::record(builder, plan, parameters);
    EXPECT_FLOAT_EQ(constants<float>(lists.front()), 0.5f);
}

TEST_F(ImageOperatorSystem, TemporalWindowAndFrameOrderFollowQuality) {
    const auto& op = registry.find("temporal.denoise");
    const auto preview = registry.prepare({"temporal.denoise"}, {ios::Quality::Preview});
    EXPECT_EQ(op.requirements(preview).temporalInputs.front().firstFrameOffset, -1);
    const auto frame = registry.prepare({"temporal.denoise"});
    const auto req = op.requirements(frame);
    EXPECT_NE(frame.program, preview.program);
    ASSERT_EQ(req.temporalInputs.size(), 1u);
    EXPECT_EQ(req.temporalInputs[0].firstFrameOffset, -2);
    EXPECT_EQ(req.temporalInputs[0].lastFrameOffset, 2);
    EXPECT_EQ(req.cache, ios::CachePolicy::TemporalWindow);
    ios::Images frames{input(),input(),input(),input(),input()};
    EXPECT_THROW(expand(frame, {frames.front()}), std::invalid_argument);
    auto plan = compile(expand(frame, frames));
    ASSERT_EQ(plan->order.size(), 1u);
    const auto& accesses = plan->order.front().accesses;
    ASSERT_EQ(accesses.size(), 6u);
    for (size_t i = 0; i < frames.size(); ++i) EXPECT_EQ(accesses[i].node, builder->graph().index(frames[i]));
    auto lists = rg::OfflineRecordingFixture::record(builder, plan, parameters);
    EXPECT_EQ(lists.front().storage().bindings(dispatch(lists.front()).bindings).size(), 6u);
}

TEST_F(ImageOperatorSystem, CachedPlanUsesCurrentFrameConstants) {
    rg::GraphPlanCache cache;
    for (double ev : {1.0, -2.0}) {
        builder = std::make_shared<rg::GraphBuilder>();
        parameters.clear();
        builder->output(expand(registry.prepare({"color.exposure", 1, {{"ev", ev}}}), {input()}));
        auto plan = cache.get(builder->graph());
        auto lists = rg::OfflineRecordingFixture::record(builder, plan, parameters);
        EXPECT_FLOAT_EQ(constants<float>(lists.front()), float(ev));
    }
    EXPECT_EQ(cache.size(), 1u);
}

TEST_F(ImageOperatorSystem, IdentitySkipsConversionsForMatchingImportedImages) {
    spec.texture.usage = hw::Usage::Sampled;
    spec.texture.format = hw::Format::RGBA8;
    spec.contract = {"sRGB", rg::AlphaMode::Premultiplied};
    auto source = input();
    auto result = expand(registry.prepare({"color.exposure"}), {source});
    EXPECT_EQ(result, source);
    EXPECT_TRUE(compile(result)->order.empty());
    EXPECT_THROW(expand(registry.prepare({"color.exposure", 1, {{"ev", 1.0}}}), {source}), std::invalid_argument);
}

TEST_F(ImageOperatorSystem, CustomOperatorCanPublishTwoOutputsAndCullUnusedBranch) {
    struct Split final : ios::ImageOperator {
        ios::OperatorDefinition d{"test.split", 2, "Split", ios::OperatorCategory::Analysis,
            {{"source"}, {"left", ios::PortDirection::Output}, {"right", ios::PortDirection::Output}}, {}};
        const ios::OperatorDefinition& definition() const override { return d; }
        ios::ImageRequirements requirements(const ios::PreparedOperator&) const override { return {{{}}}; }
        ios::ResolvedRequirements resolve(const ios::PreparedOperator& p, const ios::ImageSpec& ref) const override {
            auto result = requirements(p).resolve(ref);
            result.outputs.push_back(result.outputs.front());
            return result;
        }
        ios::Images build(const ios::PreparedOperator&, const ios::ExpansionContext& c) const override {
            return {c.compute("left", "test.left", c.inputs, c.outputs[0]),
                    c.compute("right", "test.right", c.inputs, c.outputs[1])};
        }
    };
    auto bad = std::make_shared<Split>();
    bad->d.parameters.push_back({"amount", ios::ParameterType::Number, -1.0, 0.0, 1.0});
    EXPECT_THROW(registry.registerOperator(bad), std::invalid_argument);
    registry.registerOperator(std::make_shared<Split>());
    auto frame = registry.prepare(registry.create("test.split", 2));
    const auto& op = registry.find(frame.id, frame.version);
    auto outputs = op.expand(frame, {*builder, parameters, {input()}, {spec, spec}});
    ASSERT_EQ(outputs.size(), 2u);
    auto plan = compile(outputs.back());
    ASSERT_EQ(plan->order.size(), 1u);
    EXPECT_EQ(plan->order.front().descriptor.program, "test.right");
}
}
