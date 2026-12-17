#include <RenderEngine/ImageOperatorSystem/OperatorRegistry/OperatorRegistry.hpp>
#include <RenderEngine/RenderGraph/GraphExecutor/GraphExecutor.hpp>
#include <RenderEngine/RenderCommandSystem/CommandExecutor/CommandExecutor.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/OperatorPrograms/OperatorPrograms.hpp>
#include <gtest/gtest.h>
#include <array>
#include <cstdlib>
#include <cstring>

namespace heisenberg {
namespace {
namespace ios = ImageOperatorSystem;
namespace rg = RenderGraph;
namespace hw = RenderHardwareInterface;
namespace rc = RenderCommandSystem;

TEST(ImageOperatorDevice, FiltersImpulseThroughWholeGraph) {
    ThreadManager threads;
    ThreadConfig config;
    config.workerOverride = 2;
    threads.start(config);
    hw::DriverApi api(threads, 94, {std::getenv("RENDER_HARDWARE_INTERFACE_VALIDATE") != nullptr});
    ios::OperatorRegistry registry;
    ios::registerBuiltInOperators(registry);
    auto graph = std::make_shared<rg::GraphBuilder>();
    rg::GraphRequest request;
    request.builder = graph;
    constexpr hw::Extent size{3, 3, 1};
    constexpr auto usage = hw::Usage::Sampled | hw::Usage::Storage | hw::Usage::CopySrc;
    const ios::ImageSpec spec{{size, hw::Format::RGBA16F, usage}, {"ACEScg", rg::AlphaMode::Straight}};

    // A single red impulse and an opaque black reference, stored as half floats.
    std::array<uint16_t, 3 * 3 * 4> pixels{};
    for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 0x3c00;
    auto staging = api.createBuffer({sizeof(pixels), hw::Usage::CopySrc | hw::Usage::CopyDst});
    std::vector<hw::Texture> imported;
    auto upload = [&](const char* name) {
        auto bytes = std::make_shared<hw::Bytes>(sizeof(pixels));
        std::memcpy(bytes->data(), pixels.data(), bytes->size());
        hw::TextureDescriptor desc{size, hw::Format::RGBA16F, hw::Usage::CopyDst | hw::Usage::Sampled};
        auto texture = api.createTexture(desc);
        imported.push_back(texture);
        api.upload({staging, bytes});
        api.copyToTexture({staging, texture, desc.format, {size}});
        auto handle = graph->import(name, desc, spec.contract);
        request.inputs.emplace(handle, rg::ExternalBinding{
            texture, spec.contract, {hw::Access::TransferWrite, {}, api.submit()}, {}});
        return handle;
    };
    auto black = upload("black");
    pixels[4 * 4] = 0x3c00;
    auto source = upload("impulse");

    auto apply = [&](ios::OperatorInstance instance, ios::Images inputs, ios::Quality quality = ios::Quality::Final) {
        auto prepared = registry.prepare(instance, {quality, &api.capabilities()});
        return registry.find(instance.id).expand(prepared, {*graph, request.parameters, inputs, {spec}}).front();
    };
    auto exposed = apply({"color.exposure", 1, {{"ev", 1.0}}}, {source});
    // sigma chosen so the normalized kernel is [1/4, 1/2, 1/4].
    auto blurred = apply({"filter.gaussian_blur", 1, {{"radius", int64_t(1)}, {"sigma", 0.849321800288}}}, {exposed});
    auto blended = apply({"blend.normal", 1, {{"opacity", 0.5}}}, {black, blurred});
    graph->output(apply({"temporal.denoise"}, {black, black, blended, black, black}));
    graph->output(apply({"temporal.denoise"}, {black, blended, black}, ios::Quality::Preview));

    std::map<std::string, hw::Pipeline> pipelines;
    for (const auto& pass : graph->graph().passes()) {
        const auto& id = pass.descriptor.program;
        auto& pipeline = pipelines[id];
        if (!pipeline) {
            auto program = api.createProgram(hw::imageOperatorProgram(id));
            pipeline = api.createPipeline({program});
            api.destroy(program);
        }
        request.parameters.at(pass.id).pipeline = pipeline;
    }
    api.submit().wait();
    rg::GraphExecutor executor(api);
    auto resources = executor.bind(request);
    const auto& order = resources->plan().order;
    ASSERT_EQ(order.size(), 6u);
    for (size_t step = 0; step < order.size(); ++step) {
        auto id = order[step].id;
        auto work = rg::GraphExecutor::work(resources, step, request.parameters.at(id));
        rc::CommandList list;
        rc::CommandBuilder builder(list, api.resources(), api.capabilities());
        work.record({{}, {}, {}, {}, builder, {}});
        list.seal();
        const auto& barriers = resources->barriers()[step];
        rg::GraphExecutor::barriers(api, *resources, barriers.before);
        rc::CommandExecutor::execute({api, id}, list);
        rg::GraphExecutor::barriers(api, *resources, barriers.after);
    }
    auto outputs = executor.finish(*resources, api.submit());
    ASSERT_EQ(outputs.size(), 2u);
    for (size_t i = 0; i < outputs.size(); ++i) {
        auto texture = std::get<hw::Texture>(outputs[i].resource);
        api.barrier({texture.id(), outputs[i].state, hw::Access::TransferRead});
        api.copyToBuffer({staging, texture, spec.texture.format, {size}});
        auto bytes = std::make_shared<hw::Bytes>();
        api.readback({staging, bytes, sizeof(pixels)});
        api.submit().wait();
        ASSERT_EQ(bytes->size(), sizeof(pixels));
        std::memcpy(pixels.data(), bytes->data(), bytes->size());
        // Center red is 1/4 times the temporal weight (6/16 or 2/4).
        // Each step away from center halves that value. Allow two half-float ULPs.
        for (int y = 0; y < 3; ++y) for (int x = 0; x < 3; ++x) {
            int offset = 4 * (y * 3 + x);
            int red = (i == 0 ? 0x2e00 : 0x3000) - 0x400 * ((x != 1) + (y != 1));
            EXPECT_NEAR(int(pixels[offset]), red, 2) << x << "," << y;
            EXPECT_EQ(pixels[offset + 1], 0);
            EXPECT_EQ(pixels[offset + 2], 0);
            EXPECT_EQ(pixels[offset + 3], 0x3c00);
        }
    }
    for (auto [_, pipeline] : pipelines) api.destroy(pipeline);
    for (auto texture : imported) api.destroy(texture);
    api.destroy(staging);
    api.submit().wait();
    outputs.clear();
    api.close();
    EXPECT_TRUE(threads.shutdown().empty());
}
}
} // namespace heisenberg
