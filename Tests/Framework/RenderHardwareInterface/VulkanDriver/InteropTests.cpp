#include <RenderEngine/Interop/TextureTransferRegistry.hpp>
#include <RenderEngine/Backend/LibPlacebo/PlaceboImage.hpp>
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverApi.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboGpuContext.hpp>
#include <Resources/Runtime/D3D11/D3D11Context.hpp>
#include <d3d11.h>
#include <wrl/client.h>
extern "C" {
#include <libavutil/frame.h>
}
#include <Resources/Runtime/Vulkan/VulkanContext.hpp>
#include <gtest/gtest.h>
#include <array>

namespace heisenberg::RenderHardwareInterface {

TEST(RenderHardwareInterfaceInterop, TextureTransferDirectionsAndDescriptors) {
    using namespace renderer::interop;
    for (auto [source, target] : {std::pair{TextureApi::Cpu, TextureApi::Vulkan},
                                 std::pair{TextureApi::D3D11, TextureApi::Vulkan},
                                 std::pair{TextureApi::Vulkan, TextureApi::Cpu},
                                 std::pair{TextureApi::Vulkan, TextureApi::Cuda},
                                 std::pair{TextureApi::Vulkan, TextureApi::Amf}}) {
        auto* factory = TextureTransferRegistry::find(source, target);
        ASSERT_NE(factory, nullptr);
        EXPECT_EQ(factory->sourceApi(), source);
        EXPECT_EQ(factory->targetApi(), target);
    }
    EXPECT_THROW(TextureTransferRegistry::create(TextureApi::Cuda, TextureApi::Cpu, DownloadDesc{}), std::invalid_argument);
    EXPECT_THROW(TextureTransferRegistry::create(TextureApi::Vulkan, TextureApi::Cpu, UploadDesc{}), std::invalid_argument);
    EXPECT_THROW(TextureTransferRegistry::create(TextureApi::Vulkan, TextureApi::Cpu, DownloadDesc{0}), std::invalid_argument);
    EXPECT_TRUE(TextureTransferRegistry::create<ITextureDownload>(TextureApi::Vulkan, TextureApi::Cpu, DownloadDesc{1}));
}

TEST(RenderHardwareInterfaceInterop, D3D11FrameCanBeReacquiredAfterReturn) {
    ThreadManager manager;
    manager.start(ThreadConfig{2});
    DriverApi api(manager, 10, {std::getenv("RENDER_HARDWARE_INTERFACE_VALIDATE") != nullptr});
    auto& ctx = renderer::VulkanContext::instance();
    auto& d3d = renderer::D3D11Context::instance();
    d3d.createDevice();
    using namespace renderer::interop;
    auto provider = TextureTransferRegistry::create<ITextureImport>(
        TextureApi::D3D11, TextureApi::Vulkan, D3D11ImportDesc{
        d3d.device(), d3d.context(),
        {ctx.vkInstance(), ctx.physicalDevice(), ctx.device(), ctx.graphicsQueue(), ctx.graphicsQueueFamily()},
        32, 32}
    );
    ASSERT_TRUE(provider);
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = 32;
    desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    ASSERT_EQ(d3d.device()->CreateTexture2D(&desc, nullptr, &texture), S_OK);
    AVFrame frame{};
    frame.format = AV_PIX_FMT_D3D11;
    frame.data[0] = reinterpret_cast<uint8_t*>(texture.Get());
    // Fill every slot and cancel the loans in reverse order. No CPU wait
    // between rounds should be needed for unrelated command buffers.
    std::array<ITextureImport::ImportedFrame, ITextureImport::poolSize> loans{};
    for (int round = 0; round < 4; ++round) {
        for (auto& loan : loans) {
            ASSERT_TRUE(provider->importFrame(&frame, loan));
        }
        for (auto it = loans.rbegin(); it != loans.rend(); ++it) {
            provider->releaseFrame(it->image, it->image.ready);
        }
    }
    for (size_t i = 0; i < ITextureImport::poolSize; ++i) {
        renderer::interop::ITextureImport::ImportedFrame imported;
        ASSERT_TRUE(provider->importFrame(&frame, imported));
        EXPECT_EQ(imported.dxgiFormat, DXGI_FORMAT_R16G16B16A16_FLOAT);
        EXPECT_TRUE(imported.gpuCopy);
        const auto& image = imported.image;
        TextureDescriptor sharedDesc{{32, 32, 1}, Format::RGBA16F, Usage::Sampled | Usage::Storage};
        auto t = api.importImage(borrowImage(image, sharedDesc, [provider, image](auto done) {
            provider->releaseFrame(image, done);
        }));
        auto view = api.createView({t});
        api.destroy(view);
        api.destroy(t);
        api.submit().wait();
    }
    manager.shutdown();
    provider.reset();
    EXPECT_EQ(ctx.validationErrorCount(), 0u);
}

TEST(RenderHardwareInterfaceInterop, PlaceboLoanReturnsOnCompletionAndCancellation) {
    ThreadManager manager;
    manager.start(ThreadConfig{2});
    DriverApi api(manager, 9, {std::getenv("RENDER_HARDWARE_INTERFACE_VALIDATE") != nullptr});
    auto& ctx = renderer::VulkanContext::instance();
    renderer::PlaceboGpuContext platform({ctx.vkInstance(), ctx.physicalDevice(), ctx.device(),
                                   ctx.graphicsQueueFamily(), ctx.graphicsQueue(), ctx.getInstanceProcAddr()});
    auto gpu = platform.plGpu();
    pl_tex_params params{};
    params.w = params.h = 2;
    params.format = pl_find_named_fmt(gpu, "rgba8");
    ASSERT_TRUE(params.format);
    params.host_readable = params.host_writable = params.sampleable = true;
    auto tex = pl_tex_create(gpu, &params);
    ASSERT_TRUE(tex);
    struct Owner {
        pl_gpu gpu;
        pl_tex tex;
        ~Owner() { pl_tex_destroy(gpu, &tex); }
    } owner{gpu, tex};
    api.importImage(borrowPlacebo(gpu, tex, Format::RGBA8, Usage::Sampled, 1));
    api.cancel();
    auto t = api.importImage(borrowPlacebo(gpu, tex, Format::RGBA8, Usage::CopyDst, 2));
    auto b = api.createBuffer({16, Usage::CopySrc | Usage::CopyDst});
    auto input = std::make_shared<Bytes>(16, std::byte{0x5a});
    api.upload({b, input});
    api.copyToTexture({b, t, Format::RGBA8, {{2,2,1}}});
    api.destroy(t);
    api.destroy(b);
    api.submit().wait();
    Bytes result(16);
    pl_tex_transfer_params download{};
    download.tex = tex;
    download.ptr = result.data();
    ASSERT_TRUE(pl_tex_download(gpu, &download));
    EXPECT_EQ(result, *input);
    // Deliberately leave the borrowed handle open. Failure must return the
    // texture before the caller observes the failed completion.
    api.importImage(borrowPlacebo(gpu, tex, Format::RGBA8, Usage::Sampled, 3));
    auto failed = api.submit();
    EXPECT_THROW(failed.wait(), std::invalid_argument);
    ASSERT_TRUE(pl_tex_download(gpu, &download));
    EXPECT_EQ(result, *input);
    api.close();
    manager.shutdown();
    EXPECT_EQ(ctx.validationErrorCount(), 0u);
}

} // namespace heisenberg::RenderHardwareInterface
