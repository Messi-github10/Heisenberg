#include <ResourceSystem/Device/DeviceManager.hpp>
#include <gtest/gtest.h>
#include <future>
#include <latch>
using namespace heisenberg::resource;
using namespace std::chrono_literals;
namespace {
DeviceInfo gpu(DeviceId id) {
    DeviceInfo d{id, "same model", 5, 7};
    d.d3d = d.vulkan = d.matched = true;
    return d;
}
} // namespace
TEST(DeviceSelector, DirectionalTransfersAndStrictRoles) {
    Devices s{7, {gpu(2), gpu(1)}};
    DeviceRequest r{Role{Policy::Require, 1}, Role{Policy::Require, 2}, Role{Policy::Require, 2}, false};
    EXPECT_EQ(select(s, r).error, Error::NoTransferPath);
    r.host = true;
    auto plans = select(s, r);
    ASSERT_TRUE(plans);
    auto p = plans.value.front();
    EXPECT_EQ(p.input, Transfer::Host);
    EXPECT_EQ(p.output, Transfer::Shared);
    EXPECT_TRUE(p.needsProbe);
    r.decode->fallback = true;
    EXPECT_EQ(select(s, r).error, Error::InvalidRequest);
    r.decode = Role{Policy::Require, 3};
    EXPECT_EQ(select(s, r).error, Error::DeviceMissing);
    r.decode = Role{Policy::Software};
    r.render = Role{};
    r.encode.reset();
    EXPECT_EQ(select(s, r).value.front().render, 1);
    EXPECT_TRUE(select({}, {}));
}

TEST(DeviceSelector, PreferenceOrderUnknownAndIndependentDirections) {
    auto a = gpu(1), b = gpu(2);
    a.toRender = Support::Unsupported;
    a.toEncode = Support::Verified;
    b.decode = Support::Unsupported;
    DeviceRequest request{Role{}, Role{Policy::Prefer, 1}, Role{Policy::Require, 1}};
    for (auto list : {Devices{1, {a, b}}, Devices{2, {b, a}}}) {
        auto plans = select(list, request);
        ASSERT_TRUE(plans);
        auto first = plans.value.front();
        EXPECT_EQ(first.version, list.version);
        EXPECT_EQ(first.decode, 1);
        EXPECT_EQ(first.render, 1);
        EXPECT_EQ(first.input, Transfer::Host);
        EXPECT_EQ(first.output, Transfer::Shared);
        EXPECT_TRUE(first.needsProbe);
    }
    request.decode = Role{Policy::Prefer, 2, false, false};
    EXPECT_EQ(select({3, {a, b}}, request).error, Error::Unsupported);
    request.decode->allowChange = true;
    auto plans = select({4, {a, b}}, request);
    ASSERT_TRUE(plans);
    EXPECT_EQ(plans.value.front().decode, 1);
    EXPECT_EQ(select({5, {a, a}}, request).error, Error::DeviceAmbiguous);
}
