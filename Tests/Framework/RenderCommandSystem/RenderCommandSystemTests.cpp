#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverApi.hpp>
#include <RenderEngine/RenderCommandSystem/CommandBuilder/CommandBuilder.hpp>
#include <RenderEngine/RenderCommandSystem/CommandExecutor/CommandExecutor.hpp>
#include <RenderEngine/RenderCommandSystem/CommandExecutor/BindingState.hpp>
#include <ResourceSystem/Pool/ResourcePool.hpp>
#include <gtest/gtest.h>
#include <array>
#include <cstring>
#include <fstream>
#include <future>
#include <cstdlib>

namespace heisenberg::RenderCommandSystem {

#ifdef VK_VERSION_1_0
#error Native GPU headers leaked into command construction
#endif

namespace {
using hw::Usage;
constexpr Usage transfer = Usage::CopySrc | Usage::CopyDst;
using Params = std::array<uint32_t,3>;

TEST(RenderCommands, ListTransitionsRejectInvalidOperations) {
    CommandList list;
    EXPECT_THROW(list.storage(), std::logic_error);
    list.seal();
    EXPECT_TRUE(list.storage().commands().empty());
    EXPECT_THROW(list.seal(), std::logic_error);
    EXPECT_THROW(list.reset(), std::logic_error);
    EXPECT_THROW(list.storage().bindings({1,1}), std::out_of_range);
    EXPECT_THROW(list.storage().parameters({0,1}), std::out_of_range);
    list.cancel();
    EXPECT_EQ(list.state(), CommandList::State::Cancelled);
    list.reset();
    EXPECT_EQ(list.state(), CommandList::State::Recording);
}

TEST(RenderCommands, BindingStateIncludesPipelineOffsetsAndLengths) {
    hw::HandleAllocator handles;
    auto a = handles.reserve<hw::Kind::Pipeline>();
    auto b = handles.reserve<hw::Kind::Pipeline>();
    auto buffer = handles.reserve<hw::Kind::Buffer>();
    hw::DescriptorSet base{{0,hw::BufferRange{buffer,0,16}}};
    hw::DescriptorSet shifted{{0,hw::BufferRange{buffer,16,16}}};
    hw::DescriptorSet shorter{{0,hw::BufferRange{buffer,16,8}}};
    BindingState state;
    EXPECT_TRUE(state.bind(a,base));
    EXPECT_FALSE(state.bind(a,base));
    EXPECT_TRUE(state.bind(a,shifted));
    EXPECT_TRUE(state.bind(a,shorter));
    EXPECT_TRUE(state.bind(b,shorter));
}

class RenderCommandsDevice : public testing::Test {
protected:
    ThreadManager threads;
    std::unique_ptr<hw::DriverApi> api;
    void SetUp() override {
        threads.start(ThreadConfig{2});
        api = std::make_unique<hw::DriverApi>(threads, 50, hw::DriverConfig{
            std::getenv("RENDER_HARDWARE_INTERFACE_VALIDATE") != nullptr, 32});
    }
    void TearDown() override {
        api.reset();
        EXPECT_TRUE(threads.shutdown().empty());
    }
    CommandBuilder builder(CommandList& list) {
        return {list,api->resources(),api->capabilities()};
    }
    hw::Pipeline pipeline() {
        std::ifstream file(COMMAND_TEST_SPV, std::ios::binary | std::ios::ate);
        if (!file || file.tellg() <= 0) throw std::runtime_error("Missing compute shader");
        hw::ProgramDescriptor program;
        program.code.resize(size_t(file.tellg())/4);
        file.seekg(0);
        file.read(reinterpret_cast<char*>(program.code.data()), program.code.size()*4);
        program.bindings.push_back({0,hw::BindingType::StorageBuffer});
        program.localSize = {4,1,1};
        program.pushConstantBytes = sizeof(Params);
        auto shader = api->createProgram(std::move(program));
        auto p = api->createPipeline({shader});
        api->destroy(shader);
        return p;
    }
};

TEST_F(RenderCommandsDevice, SnapshotDispatchReuseAndCopyOnGpu) {
    auto p = pipeline();
    auto data = api->createBuffer({32,transfer | Usage::Storage});
    auto target = api->createBuffer({32,transfer});
    auto input = std::make_shared<hw::Bytes>(32);
    std::array<uint32_t,8> values{1,2,3,4,5,6,7,8};
    std::memcpy(input->data(),values.data(),32);
    api->upload({data,input});
    CommandList list;
    auto build = builder(list);
    auto descriptors = hw::DescriptorSet{{0,hw::BufferRange{data,0,32}}};
    Params params{2,1,7};
    build.dispatch(p,{7,1,1},descriptors,std::as_bytes(std::span(params)));
    params = {3,4,7};
    build.dispatch(p,{7,1,1},descriptors,std::as_bytes(std::span(params)));
    descriptors.clear();
    params.fill(0);
    build.copy(hw::CopyBuffer{data,target,32});
    list.seal();
    auto cmds = list.storage().commands();
    ASSERT_EQ(cmds.size(),3u);
    EXPECT_EQ(std::get<DispatchCommand>(cmds[0]).groups.x,2u);
    EXPECT_EQ(std::get<DispatchCommand>(cmds[1]).constants.offset,16u);
    EXPECT_THROW(build.copy(hw::CopyBuffer{data,target,4}),std::logic_error);
    EXPECT_THROW(api->destroy(data),std::logic_error);
    EXPECT_THROW(api->destroy(p),std::logic_error);
    auto stats = CommandExecutor::execute({*api,42},list);
    EXPECT_EQ(stats.bindings,1u);
    EXPECT_EQ(stats.dispatches,2u);
    EXPECT_EQ(stats.copies,1u);
    EXPECT_THROW(CommandExecutor::execute({*api,42},list),std::logic_error);
    EXPECT_EQ(list.state(),CommandList::State::Executed);
    list.reset();
    auto output = std::make_shared<hw::Bytes>();
    api->readback({target,output,32});
    api->destroy(data);
    api->destroy(target);
    api->destroy(p);
    api->submit().wait();
    ASSERT_EQ(output->size(),32u);
    std::memcpy(values.data(),output->data(),32);
    EXPECT_EQ(values,(std::array<uint32_t,8>{13,19,25,31,37,43,49,8}));
    EXPECT_TRUE(api->debug().live.empty());
}

TEST_F(RenderCommandsDevice, ParallelListsReplayInPassOrder) {
    auto p = pipeline();
    auto b = api->createBuffer({16,transfer | Usage::Storage});
    api->upload({b,std::make_shared<hw::Bytes>(16)});
    std::array<CommandList,2> lists;
    auto worker = [&](size_t i) {
        auto build = builder(lists[i]);
        Params params{3,uint32_t(i+1),4};
        build.dispatch(p,{4},{{0,hw::BufferRange{b,0,16}}},std::as_bytes(std::span(params)));
        lists[i].seal();
    };
    auto second = std::async(std::launch::async,worker,1);
    auto first = std::async(std::launch::async,worker,0);
    second.get();
    first.get();
    auto stats = CommandExecutor::execute({*api,10},lists);
    EXPECT_EQ(stats.bindings,1u);
    lists[0].reset();
    worker(0);
    EXPECT_EQ(CommandExecutor::execute({*api,11},lists[0]).bindings,1u);
    auto out = std::make_shared<hw::Bytes>();
    api->readback({b,out,16});
    api->destroy(p);
    api->destroy(b);
    api->submit().wait();
    uint32_t n;
    std::memcpy(&n,out->data(),4);
    EXPECT_EQ(n,16u);
}

TEST_F(RenderCommandsDevice, PaddedTextureSubregionRoundtrip) {
    auto src = api->createBuffer({64,transfer});
    auto dst = api->createBuffer({16,transfer});
    auto a = api->createTexture({{4,4},hw::Format::RGBA8,transfer});
    auto b = api->createTexture({{2,2},hw::Format::RGBA8,transfer});
    auto data = std::make_shared<hw::Bytes>(64);
    for (size_t i=0;i<data->size();++i) (*data)[i] = std::byte(i);
    api->upload({src,data});
    CommandList list;
    auto build = builder(list);
    build.copy(BufferToTexture{{src,a,hw::Format::RGBA8,{{2,2},{1,1,0}},4,16}});
    build.copy(hw::CopyTexture{a,b,{{2,2},{1,1,0}}});
    build.copy(TextureToBuffer{{dst,b,hw::Format::RGBA8,{{2,2}}}});
    list.seal();
    EXPECT_EQ(CommandExecutor::execute({*api,3},list).copies,3u);
    auto out = std::make_shared<hw::Bytes>();
    api->readback({dst,out,16});
    api->destroy(a);
    api->destroy(b);
    api->destroy(src);
    api->destroy(dst);
    api->submit().wait();
    ASSERT_EQ(out->size(),16u);
    for (size_t i=0;i<16;++i) EXPECT_EQ((*out)[i],(*data)[i+(i<8?4:12)]);
}

TEST_F(RenderCommandsDevice, InvalidCommandsLeaveListAndPinsUnchanged) {
    auto p = pipeline();
    auto data = api->createBuffer({32,transfer | Usage::Storage});
    auto t = api->createTexture({{4,4},hw::Format::RGBA8,transfer});
    CommandList list;
    auto build = builder(list);
    Params params{};
    auto constants = std::as_bytes(std::span(params));
    hw::DescriptorSet ds{{0,hw::BufferRange{data,0,32}}};
    EXPECT_THROW(build.dispatch(p,{1},ds),CommandError);
    EXPECT_THROW(build.dispatch(p,{0},ds,constants),CommandError);
    auto constrained = api->capabilities();
    constrained.maxGroups.x = 1;
    CommandBuilder limited(list,api->resources(),constrained);
    EXPECT_THROW(limited.dispatch(p,{5},ds,constants),CommandError);
    EXPECT_THROW(build.dispatch(p,{1},{},constants),CommandError);
    EXPECT_THROW(build.dispatch(p,{1},{{0,hw::ImageBinding{}}},constants),CommandError);
    EXPECT_THROW(build.dispatch(p,{1},{ds[0],ds[0]},constants),CommandError);
    EXPECT_THROW(build.copy(hw::CopyBuffer{data,data,16,0,8}),CommandError);
    EXPECT_THROW(build.copy(hw::CopyBuffer{data,data,4,UINT64_MAX,0}),CommandError);
    EXPECT_THROW(build.copy(BufferToTexture{{data,t,hw::Format::RGBA8,{{2,2}},0,4}}),CommandError);
    EXPECT_THROW(build.copy(TextureToBuffer{{data,t,hw::Format::RGBA8,{{2,2},{3,3}}}}),CommandError);
    EXPECT_EQ(list.size(),0u);
    EXPECT_FALSE(api->pinned(p.id()));
    EXPECT_FALSE(api->pinned(data.id()));
    build.copy(hw::CopyBuffer{data,data,8,0,16});
    try {
        build.dispatch(p,{4},{{9,hw::BufferRange{data,0,16}}},constants);
        FAIL();
    } catch (const CommandError& error) {
        EXPECT_EQ(error.index,1u);
        EXPECT_EQ(error.field,"bindings");
        EXPECT_EQ(error.slot,9u);
    }
    EXPECT_EQ(list.size(),1u);
    list.cancel();
    EXPECT_FALSE(api->pinned(data.id()));
    api->cancel();
}

TEST_F(RenderCommandsDevice, CancelledCreationRejectedBeforeAnyReplay) {
    auto b = api->createBuffer({16,transfer});
    CommandList list;
    builder(list).copy(hw::CopyBuffer{b,b,8,0,8});
    list.seal();
    api->cancel();
    auto next = api->createBuffer({16,transfer});
    auto before = api->remaining();
    EXPECT_THROW(CommandExecutor::execute({*api,4},list),std::invalid_argument);
    EXPECT_EQ(api->remaining(),before);
    EXPECT_EQ(list.state(),CommandList::State::Sealed);
    list.cancel();
    api->destroy(next);
    api->submit().wait();
}

TEST_F(RenderCommandsDevice, CapacityFailurePreservesEarlierCommandsAndAllowsRetry) {
    auto b = api->createBuffer({16,transfer});
    CommandList list;
    auto build = builder(list);
    for (int i=0;i<32;++i) build.copy(hw::CopyBuffer{b,b,8,0,8});
    list.seal();
    EXPECT_THROW(CommandExecutor::execute({*api,0},list),std::length_error);
    EXPECT_EQ(api->remaining(),31u);
    api->submit().wait();
    EXPECT_EQ(CommandExecutor::execute({*api,0},list).copies,32u);
    api->submit().wait();
    api->destroy(b);
    api->submit().wait();
}

TEST_F(RenderCommandsDevice, PoolCannotRecyclePinnedResource) {
    resource::gpu::ResourcePool pool(*api);
    auto loan = pool.buffer({32,transfer});
    auto done = api->submit();
    pool.release(loan,done,hw::Access::TransferRead);
    done.wait();
    CommandList list;
    builder(list).copy(hw::CopyBuffer{loan.handle,loan.handle,8,0,16});
    list.seal();
    EXPECT_EQ(pool.trim(),0u);
    EXPECT_EQ(pool.collect().idle,0u);
    list.cancel();
    EXPECT_EQ(pool.collect().idle,1u);
    pool.close();
}

TEST_F(RenderCommandsDevice, GraphicsWorkFailsExplicitly) {
    auto b = api->createBuffer({64,transfer});
    CommandList list;
    DrawCommand draw{};
    draw.vertices = {b,0,64};
    draw.stride = 16;
    draw.count = 8;
    auto check = [&](const char* field) {
        try {
            builder(list).draw(draw);
            FAIL();
        } catch (const CommandError& error) { EXPECT_EQ(error.field,field); }
    };
    check("vertices");
    draw.count = 4;
    check("draw");
    EXPECT_EQ(list.size(),0u);
    api->cancel();
}
} // namespace

} // namespace heisenberg::RenderCommandSystem
