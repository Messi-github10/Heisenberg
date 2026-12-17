#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverApi.hpp>
#ifdef VK_VERSION_1_0
#error Native GPU headers leaked through DriverApi
#endif
#include <gtest/gtest.h>
#include <fstream>
#include <cstring>
#include <unordered_set>

namespace heisenberg::RenderHardwareInterface {
namespace {

TEST(RenderHardwareInterface, StrongHandlesRejectStaleAndForeignReferences) {
    static_assert(!std::is_convertible_v<Texture, Buffer>);
    HandleAllocator a, b;
    auto first = a.reserve<Kind::Texture>("input");
    EXPECT_FALSE(b.valid(first.id()));
    EXPECT_THROW(b.check(first.id()), std::invalid_argument);
    EXPECT_EQ(a.debug().live.at(first.id()), "input");
    a.close(first.id());
    EXPECT_THROW(a.close(first.id()), std::invalid_argument);
    auto other = a.reserve<Kind::Texture>();
    EXPECT_NE(first.id().slot, other.id().slot);
    a.recycle(first.id());
    auto next = a.reserve<Kind::Texture>();
    EXPECT_EQ(first.id().slot, next.id().slot);
    EXPECT_FALSE(a.valid(first.id()));
    std::unordered_set<Texture> ids{first, next};
    EXPECT_EQ(ids.size(), 2u);
    EXPECT_EQ(a.debug().duplicateClose, 1u);
}

TEST(RenderHardwareInterface, WrapAndReturnOnlyAfterConsumption) {
    CommandBufferQueue queue(3);
    CommandStream stream;
    stream.noop();
    stream.noop();
    auto p = queue.publish(stream);
    auto first = queue.wait();
    ASSERT_TRUE(first);
    EXPECT_EQ(first->range.count, 2u);
    stream.noop();
    stream.noop();
    auto blocked = std::async(std::launch::async, [&] { return queue.publish(stream); });
    EXPECT_EQ(blocked.wait_for(std::chrono::milliseconds(20)), std::future_status::timeout);
    queue.release(*first);
    EXPECT_EQ(blocked.get().value, p.value + 1);
    queue.close();
    auto last = queue.wait();
    ASSERT_TRUE(last);
    auto parts = queue.parts(*last);
    EXPECT_EQ(parts[0].size(), 1u);
    EXPECT_EQ(parts[1].size(), 1u);
    queue.release(*last);
    EXPECT_FALSE(queue.wait());
    EXPECT_THROW(queue.publish(stream), std::logic_error);
}

TEST(RenderHardwareInterface, CloseWakesBlockedProducerAndReleasesPayload) {
    CommandBufferQueue queue(1);
    CommandStream stream;
    auto data = std::make_shared<Bytes>(4);
    std::weak_ptr<Bytes> weak = data;
    stream.upload({{}, std::move(data)});
    queue.publish(stream);
    stream.noop();
    auto producer = std::async(std::launch::async, [&] { return queue.publish(stream); });
    queue.close();
    EXPECT_THROW(producer.get(), std::logic_error);
    auto batch = queue.wait();
    ASSERT_TRUE(batch);
    EXPECT_FALSE(weak.expired());
    queue.release(*batch);
    EXPECT_TRUE(weak.expired());
}

ProgramDescriptor program() {
    std::ifstream file(RENDER_HARDWARE_INTERFACE_TEST_SPV, std::ios::binary | std::ios::ate);
    if (!file || file.tellg() <= 0) throw std::runtime_error("Missing test shader");
    ProgramDescriptor result;
    result.code.resize(size_t(file.tellg()) / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(result.code.data()), result.code.size() * 4);
    result.bindings.push_back({0, BindingType::StorageBuffer});
    return result;
}

class RenderHardwareInterfaceGpu : public testing::Test {
protected:
    ThreadManager manager;
    std::unique_ptr<DriverApi> api;
    void SetUp() override {
        manager.start(ThreadConfig{2});
        api = std::make_unique<DriverApi>(manager, 1, DriverConfig{std::getenv("RENDER_HARDWARE_INTERFACE_VALIDATE") != nullptr, 32});
        EXPECT_TRUE(api->capabilities().timelineSemaphore);
        std::cout << "RenderHardwareInterface device: " << api->capabilities().device << '\n';
    }
    void TearDown() override {
        api.reset();
        EXPECT_TRUE(manager.shutdown().empty());
    }
};

TEST_F(RenderHardwareInterfaceGpu, DispatchCopyReadbackAndRetire) {
    auto data = std::make_shared<Bytes>(16);
    uint32_t values[]{1, 2, 3, 4};
    std::memcpy(data->data(), values, sizeof(values));
    auto src = api->createBuffer({16, Usage::Storage | Usage::CopySrc | Usage::CopyDst}, "data");
    auto dst = api->createBuffer({16, Usage::CopySrc | Usage::CopyDst});
    auto shader = api->createProgram(program());
    auto pipeline = api->createPipeline({shader, {{0, 3}}});
    auto duplicate = api->createPipeline({shader, {{0, 3}}});
    api->destroy(shader);
    api->destroy(duplicate);
    api->upload({src, data});
    auto first = api->submit();
    api->barrier({src.id(), Access::TransferWrite, Access::ComputeReadWrite});
    api->dispatch({pipeline, {4,1,1}, {{0, BufferRange{src,0,16}}}});
    api->copyBuffer({src, dst, 16});
    auto result = std::make_shared<Bytes>();
    api->readback({dst, result, 16});
    api->destroy(pipeline);
    api->destroy(src);
    api->destroy(dst);
    EXPECT_THROW(api->destroy(src), std::invalid_argument);
    std::promise<std::function<void()>> message;
    int calls = 0;
    auto last = api->submit({[&](auto fn) { message.set_value(std::move(fn)); },
                             [&](auto error) { EXPECT_FALSE(error); ++calls; }});
    first.wait();
    last.wait();
    message.get_future().get()();
    EXPECT_EQ(calls, 1);
    ASSERT_EQ(result->size(), sizeof(values));
    std::memcpy(values, result->data(), sizeof(values));
    EXPECT_EQ(values[0], 4u);
    EXPECT_EQ(values[3], 13u);
    EXPECT_TRUE(api->debug().live.empty());
}

TEST_F(RenderHardwareInterfaceGpu, TextureRoundtripAndCancellation) {
    auto discarded = api->createSampler({});
    api->cancel();
    EXPECT_THROW(api->destroy(discarded), std::invalid_argument);
    auto t = api->createTexture({{2,2,2}, Format::RGBA8, Usage::Sampled | Usage::CopySrc | Usage::CopyDst});
    auto v = api->createView({t});
    auto s = api->createSampler({});
    auto copy = api->createSampler({});
    auto b = api->createBuffer({32, Usage::CopySrc | Usage::CopyDst});
    auto bytes = std::make_shared<Bytes>(32, std::byte{0x42});
    api->upload({b, bytes});
    PixelBufferDescriptor layout{b,t,Format::RGBA8,{{2,2,2}}};
    api->copyToTexture(layout);
    api->upload({b, std::make_shared<Bytes>(32)});
    api->copyToBuffer(layout);
    auto output = std::make_shared<Bytes>();
    api->readback({b, output, 32});
    api->submit().wait();
    EXPECT_EQ(*output, *bytes);
    api->destroy(t);
    api->cancel();
    api->destroy(t);
    api->destroy(v);
    api->destroy(s);
    api->destroy(copy);
    api->destroy(b);
    api->submit().wait();
    EXPECT_TRUE(api->debug().live.empty());
}

TEST_F(RenderHardwareInterfaceGpu, RejectInvalidRangeAndClose) {
    auto b = api->createBuffer({8, Usage::CopyDst});
    api->upload({b, std::make_shared<Bytes>(16)});
    auto failed = api->submit();
    EXPECT_THROW(failed.wait(), std::invalid_argument);
    EXPECT_THROW(api->submit(), std::logic_error);
    EXPECT_THROW(api->createSampler({}), std::logic_error);
}

TEST_F(RenderHardwareInterfaceGpu, IndependentDriversShareDeviceButNotHandles) {
    DriverApi second(manager, 2);
    auto usage = Usage::CopySrc | Usage::CopyDst;
    auto a = api->createBuffer({64, usage});
    auto b = second.createBuffer({64, usage});
    EXPECT_THROW(api->destroy(b), std::invalid_argument);
    EXPECT_THROW(second.upload({a, std::make_shared<Bytes>(64)}), std::invalid_argument);
    auto first = std::make_shared<Bytes>();
    auto other = std::make_shared<Bytes>();
    api->upload({a, std::make_shared<Bytes>(64, std::byte{1})});
    second.upload({b, std::make_shared<Bytes>(64, std::byte{2})});
    api->readback({a, first, 64});
    second.readback({b, other, 64});
    api->destroy(a);
    second.destroy(b);
    auto one = api->submit();
    auto two = second.submit();
    two.wait();
    one.wait();
    EXPECT_EQ(*first, Bytes(64, std::byte{1}));
    EXPECT_EQ(*other, Bytes(64, std::byte{2}));
}

TEST_F(RenderHardwareInterfaceGpu, ShutdownDrainsPublishedWork) {
    Completion last;
    for (int i = 0; i < 50; ++i) {
        auto b = api->createBuffer({32, Usage::CopySrc});
        api->destroy(b);
        last = api->submit();
    }
    EXPECT_TRUE(manager.shutdown().empty());
    last.wait();
    EXPECT_TRUE(last.ready());
    EXPECT_EQ(api->debug().recycled, 50u);
}

} // namespace
} // namespace heisenberg::RenderHardwareInterface
