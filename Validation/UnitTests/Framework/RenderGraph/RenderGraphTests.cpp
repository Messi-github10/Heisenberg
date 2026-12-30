#include <RenderEngine/MultithreadedRendering/RenderThread/RenderThread.hpp>
#include <RenderEngine/MultithreadedRendering/RenderSnapshot/RenderSnapshotBuilder.hpp>
#include <RenderEngine/RenderGraph/GraphBuilder/GraphBuilder.hpp>
#include <gtest/gtest.h>

#ifdef VK_VERSION_1_0
#error Native Vulkan headers leaked into RenderGraph
#endif

#include <array>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace heisenberg::RenderGraph {
namespace {
namespace mt = heisenberg::MultithreadedRendering;
namespace hw = heisenberg::RenderHardwareInterface;
namespace rg = heisenberg::RenderGraph;
namespace rc = heisenberg::RenderCommandSystem;
namespace pr = heisenberg::ParallelRendering;

mt::Snapshot blank() {
    renderer::RenderRequest request;
    request.blank = true;
    return mt::RenderSnapshotBuilder::build(request,1,1).snapshot;
}

class RenderGraphDevice : public testing::Test {
protected:
    ThreadManager threads;
    mt::RenderThread render{threads,82};

    void SetUp() override {
        ThreadConfig config;
        config.workerOverride = 2;
        threads.start(config);
    }
    void TearDown() override {
        render.stop();
        EXPECT_TRUE(threads.shutdown().empty());
    }
};

TEST_F(RenderGraphDevice, ExecutesGraphAndHandsOffImportedOutput) {
    hw::Buffer data;
    hw::Pipeline pipeline;
    hw::Completion uploadPoint;
    std::array<uint32_t,4> input{1,2,3,4};
    auto upload = std::make_shared<hw::Bytes>(sizeof(input));
    std::memcpy(upload->data(),input.data(),sizeof(input));

    auto graph = std::make_shared<rg::GraphBuilder>();
    auto resource = graph->import("data",hw::BufferDescriptor{
        sizeof(input),hw::Usage::Storage | hw::Usage::CopySrc | hw::Usage::CopyDst});
    auto pass = graph->addPass({"scale",rg::PassType::Compute,false,"scale",
                                {{0,hw::BindingType::StorageBuffer}},12});
    auto output = pass.readWrite(resource);
    graph->output(output);
    pass.record([output](const rg::PassContext& context, rc::CommandBuilder& commands) {
        commands.dispatch(context.pipeline(),context.extent(),
                          {{0,context.buffer(output,hw::Access::ComputeReadWrite)}},
                          context.parameters());
    });

    mt::FrameConfig config;
    config.driver.enableValidation = std::getenv("RENDER_HARDWARE_INTERFACE_VALIDATE") != nullptr;
    render.startFrames([&](const auto&,auto) {
        mt::FramePlan plan;
        rg::GraphRequest request;
        request.builder = graph;
        request.inputs.emplace(resource,rg::ExternalBinding{
            data,{}, {hw::Access::TransferWrite,{},uploadPoint}, {}});
        std::array<uint32_t,3> constants{2,1,4};
        hw::Bytes bytes(sizeof(constants));
        std::memcpy(bytes.data(),constants.data(),sizeof(constants));
        request.parameters.emplace(pass.id(),rg::PassParameters{pipeline,{4,1,1},std::move(bytes),1});
        plan.graph = std::move(request);
        return plan;
    },config);
    render.postSync([&] {
        auto& api = render.driver();
        std::ifstream shader(COMMAND_TEST_SPV,std::ios::binary | std::ios::ate);
        ASSERT_GT(shader.tellg(),0);
        hw::ProgramDescriptor program;
        program.code.resize(size_t(shader.tellg())/4);
        shader.seekg(0);
        shader.read(reinterpret_cast<char*>(program.code.data()),std::streamsize(program.code.size()*4));
        program.bindings.push_back({0,hw::BindingType::StorageBuffer});
        program.pushConstantBytes = 12;
        program.localSize = {4,1,1};
        auto handle = api.createProgram(std::move(program));
        pipeline = api.createPipeline({handle});
        api.destroy(handle);
        data = api.createBuffer({sizeof(input),hw::Usage::Storage | hw::Usage::CopySrc | hw::Usage::CopyDst});
        api.upload({data,upload});
        uploadPoint = api.submit();
    });
    auto promise = std::make_shared<std::promise<mt::FrameCompletion>>();
    auto result = promise->get_future();
    EXPECT_EQ(render.submit({blank(),[promise](auto completion) {
        promise->set_value(std::move(completion));
    },mt::FrameSource::Export}),mt::Admission::Accepted);
    auto completion = result.get();
    ASSERT_EQ(completion.status,mt::FrameStatus::Succeeded) << (completion.diagnostics.empty() ? "" : completion.diagnostics.front());
    ASSERT_EQ(completion.output.graphOutputs.size(),1u);
    EXPECT_EQ(completion.output.graphOutputs.front().handle,output);
    completion.output.graphOutputs.clear();

    auto readback = std::make_shared<hw::Bytes>();
    hw::Completion readPoint;
    render.postSync([&] {
        auto& api = render.driver();
        api.readback({data,readback,sizeof(input)});
        readPoint = api.submit();
    });
    readPoint.wait();
    std::array<uint32_t,4> actual{};
    std::memcpy(actual.data(),readback->data(),sizeof(actual));
    EXPECT_EQ(actual,(std::array<uint32_t,4>{3,5,7,9}));
    render.postSync([&] {
        auto& api = render.driver();
        api.destroy(data);
        api.destroy(pipeline);
        api.submit();
    });
}

TEST_F(RenderGraphDevice, BuildsFromPreparedDataAndTransitionsUntouchedImportedOutput) {
    hw::Buffer data;
    hw::Completion uploadPoint;
    auto graph = std::make_shared<rg::GraphBuilder>();
    auto resource = graph->import("passthrough",hw::BufferDescriptor{
        16,hw::Usage::Storage | hw::Usage::CopySrc | hw::Usage::CopyDst});
    graph->output(resource);

    mt::FrameConfig config;
    config.driver.enableValidation = std::getenv("RENDER_HARDWARE_INTERFACE_VALIDATE") != nullptr;
    render.startFrames([&](const auto&,auto) {
        mt::FramePlan plan;
        pr::LayerWork preparation;
        preparation.evaluate = [](auto&,pr::PreparedLayer& prepared,auto) {
            prepared.parameters = {std::byte{0x2a}};
        };
        plan.preparation.push_back(std::move(preparation));
        plan.planGraph = [&](std::span<const pr::PreparedLayer> prepared) {
            EXPECT_EQ(prepared.size(),1u);
            if (prepared.size() != 1 || prepared.front().parameters.size() != 1 ||
                prepared.front().parameters.front() != std::byte{0x2a})
                throw std::runtime_error("Prepared graph parameters are missing");
            rg::GraphRequest request;
            request.builder = graph;
            request.inputs.emplace(resource,rg::ExternalBinding{
                data,{}, {hw::Access::TransferWrite,hw::Access::ComputeRead,uploadPoint}, {}});
            return request;
        };
        return plan;
    },config);
    render.postSync([&] {
        auto& api = render.driver();
        data = api.createBuffer({16,hw::Usage::Storage | hw::Usage::CopySrc | hw::Usage::CopyDst});
        auto bytes = std::make_shared<hw::Bytes>(16);
        api.upload({data,bytes});
        uploadPoint = api.submit();
    });
    auto promise = std::make_shared<std::promise<mt::FrameCompletion>>();
    auto result = promise->get_future();
    EXPECT_EQ(render.submit({blank(),[promise](auto completion) {
        promise->set_value(std::move(completion));
    },mt::FrameSource::Export}),mt::Admission::Accepted);
    auto completion = result.get();
    ASSERT_EQ(completion.status,mt::FrameStatus::Succeeded)
        << (completion.diagnostics.empty() ? "" : completion.diagnostics.front());
    ASSERT_EQ(completion.output.graphOutputs.size(),1u);
    EXPECT_EQ(completion.output.graphOutputs.front().handle,resource);
    EXPECT_EQ(completion.output.graphOutputs.front().state,hw::Access::ComputeRead);
    completion.output.graphOutputs.clear();
    render.postSync([&] {
        auto& api = render.driver();
        api.destroy(data);
        api.submit();
    });
}
}
}
