#include <Resources/ResourceBusy.hpp>
#include "TextureInput.hpp"
#include "Interop/TextureTransferRegistry.hpp"

#include <RenderEngine/Backend/LibPlacebo/PlaceboRenderer.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanInterop.hpp>
#include <RenderEngine/Backend/LibPlacebo/PlaceboColorSpace.hpp>
#include <Resources/Runtime/D3D11/D3D11Context.hpp>
#include <Resources/ResourceSystem.hpp>
#include <Media/Frame/PooledFrame.hpp>

#include <Utiles/Performance/IPerformance.hpp>
#include <wrl/client.h>
#include <d3d11.h>

#include <algorithm>
#include <map>
#include <set>
extern "C" {
#include <libavutil/hwcontext.h>
#include <libplacebo/vulkan.h>
}

namespace heisenberg::renderer {
namespace rhi = RenderHardwareInterface;

namespace {
using namespace effects;
using namespace heisenberg::vulkan;
constexpr VkImageUsageFlags imageUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

void require(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

pl_frame rgb(pl_tex texture, int w, int h) {
    pl_frame frame{};
    frame.num_planes = 1;
    frame.planes[0].texture = texture;
    frame.planes[0].components = 4;
    for (int i = 0; i < 4; ++i) {
        frame.planes[0].component_mapping[i] = i;
    }
    frame.repr.sys = PL_COLOR_SYSTEM_RGB;
    frame.repr.levels = PL_COLOR_LEVELS_FULL;
    frame.repr.alpha = PL_ALPHA_INDEPENDENT;
    frame.color = workingColorSpace();
    frame.crop = {0, 0, static_cast<float>(w), static_cast<float>(h)};
    return frame;
}

pl_tex wrap(pl_gpu gpu, const VulkanImageRef& image) {
    pl_vulkan_wrap_params params{};
    params.image = image.image;
    params.width = static_cast<int>(image.extent.width);
    params.height = static_cast<int>(image.extent.height);
    params.format = image.vkFormat;
    params.usage = image.usage;
    auto tex = pl_vulkan_wrap(gpu, &params);
    require(tex != nullptr, "Cannot wrap renderer image");
    pl_vulkan_release_params release{};
    release.tex = tex;
    release.layout = image.layout;
    release.qf = image.queueFamilyIndex;
    release.semaphore.sem = image.ready.semaphore;
    release.semaphore.value = image.ready.value;
    pl_vulkan_release_ex(gpu, &release);
    return tex;
}

} // namespace

struct TextureInput::Impl {
    using InteropKey = std::tuple<int, int, size_t>;
    pl_gpu gpu;
    PlaceboRenderer& placeboRenderer;
    VulkanImageContext context;
    resource::DeviceLease decodeLease;
    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3dContext;
    std::shared_ptr<interop::IPlaneUpload> software;
    std::map<InteropKey, std::shared_ptr<interop::ITextureImport>> interops;
    std::set<InteropKey> activeInterops;
    std::map<std::pair<int, int>, size_t> extentUses;

    Impl(
        pl_gpu gpu,
        PlaceboRenderer& renderer,
        VulkanImageContext context,
        ID3D11Device* device,
        ID3D11DeviceContext* dc
    )
        : gpu(gpu), placeboRenderer(renderer), context(context), d3dDevice(device), d3dContext(dc),
          software(
              interop::TextureTransferRegistry::create<interop::IPlaneUpload>(
                  interop::TextureApi::Cpu,
                  interop::TextureApi::Vulkan,
                  interop::UploadDesc{gpu}
              )
          ) {}

    std::shared_ptr<interop::ITextureImport> interopFor(InteropKey key) {
        const auto found = interops.find(key);
        if (found != interops.end()) {
            return found->second;
        }

        auto next = interop::TextureTransferRegistry::create<interop::ITextureImport>(
            interop::TextureApi::D3D11, interop::TextureApi::Vulkan,
            interop::D3D11ImportDesc{
                d3dDevice.Get(), d3dContext.Get(), context, std::get<0>(key), std::get<1>(key)
            }
        );
        if (!next) {
            return {};
        }
        return interops.emplace(key, std::move(next)).first->second;
    }

    void unpack(const pl_frame& input, RenderedFrame& output) {
        const auto image = FrameAccess::image(output);
        auto texture = wrap(gpu, image);
        auto target = rgb(texture, image.extent.width, image.extent.height);
        auto source = input;
        source.color = target.color;
        const bool ok = placeboRenderer.render(&source, &target, PlaceboPass::Unpack);

        // Hand off directly to the graph. Its import waits on this timeline.
        // The frame also owns the signal when recording is cancelled early.
        const auto ready = FrameAccess::completionSignal(output);
        pl_vulkan_hold_params hold{};
        hold.tex = texture;
        hold.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        hold.qf = image.queueFamilyIndex;
        hold.semaphore = {ready.semaphore, ready.value};
        const bool held = pl_vulkan_hold_ex(gpu, &hold);
        if (held) {
            pl_gpu_flush(gpu);
            FrameAccess::publish(output);
        } else {
            // No signal will be available to protect the underlying allocation.
            pl_gpu_finish(gpu);
        }
        pl_tex_destroy(gpu, &texture);
        require(held && ok, "libplacebo unpack failed");
    }

    Input importFrame(
        const AVFrame* av,
        const resource::DeviceLease& renderLease,
        int64_t position,
        AVRational timeBase,
        VkExtent2D preview
    ) {
        const rhi::TextureDescriptor desc{
            {uint32_t(av->width), uint32_t(av->height), 1}, rhi::Format::RGBA16F, rhi::Usage::Sampled
        };
        std::optional<rhi::ExternalImage> result;
        int dxgiFormat = 0;
        bool hostTransfer = false, gpuCopy = false;
        std::shared_ptr<AVFrame> readback;
        if (av->format == AV_PIX_FMT_D3D11 && renderLease.key().generation) {
            auto& resources = resource::applicationResources();
            if (!decodeLease) {
                interops.clear();
                decodeLease = resources.videoDevice(resource::Api::D3D11).value;
                auto native = decodeLease.context<D3D11Context>();
                require(native != nullptr, "D3D11 device unavailable");
                d3dDevice = native->device();
                d3dContext = native->context();
            }
            require(av->data[0] != nullptr, "Missing D3D11 texture");
            Microsoft::WRL::ComPtr<ID3D11Device> owner;
            reinterpret_cast<ID3D11Texture2D*>(av->data[0])->GetDevice(&owner);
            require(owner.Get() == d3dDevice.Get(), "Stale D3D11 surface generation");
            hostTransfer = decodeLease.key().id != renderLease.key().id;
        }
        if (av->format == AV_PIX_FMT_D3D11 && !hostTransfer) {
            require(d3dDevice && d3dContext, "D3D11 source needs interop device");
            require(av->data[0] != nullptr, "D3D11 source needs a texture");
            int width = av->width, height = av->height;
            if (preview.width && preview.height) {
                D3D11_TEXTURE2D_DESC source{};
                reinterpret_cast<ID3D11Texture2D*>(av->data[0])->GetDesc(&source);
                if (source.Format == DXGI_FORMAT_NV12 || source.Format == DXGI_FORMAT_P010) {
                    width = std::min(width, int(preview.width));
                    height = std::min(height, int(preview.height));
                }
            }
            const auto index = extentUses[{width, height}]++;
            const InteropKey key{width, height, index / interop::ITextureImport::poolSize};
            activeInterops.insert(key);
            auto interop = interopFor(key);
            interop::ITextureImport::ImportedFrame frame;
            if (!interop || !interop->importFrame(av, frame)) {
                if (frame.temporary) {
                    throw resource::ResourceBusy("D3D11/Vulkan shared texture temporarily unavailable");
                }
                interops.erase(key);
                throw std::runtime_error("Same-device D3D11/Vulkan texture sharing failed");
            } else {
                dxgiFormat = frame.dxgiFormat;
                gpuCopy = frame.gpuCopy;
                const auto& imported = frame.image;
                rhi::TextureDescriptor sharedDesc{
                    {imported.extent.width, imported.extent.height, 1},
                    rhi::Format::RGBA16F,
                    rhi::Usage::Sampled | rhi::Usage::Storage
                };
                result.emplace(rhi::borrowImage(imported, sharedDesc, [interop, imported](auto done) {
                    interop->releaseFrame(imported, done);
                }));
            }
        }
        if (hostTransfer) {
            auto& resources = resource::applicationResources();
            require(resources.config().host && av->hw_frames_ctx, "NoTransferPath");
            PERF_SCOPE("Resource.Transfer");
            auto fmt = reinterpret_cast<AVHWFramesContext*>(av->hw_frames_ctx->data)->sw_format;
            readback.reset(av_frame_alloc(), [](AVFrame* f) { av_frame_free(&f); });
            require(bool(readback), "Readback frame allocation failed");
            auto* f = readback.get();
            f->format = fmt;
            f->width = av->width;
            f->height = av->height;
            require(allocatePooledFrame(*f, "D3D11 readback"), "Readback budget unavailable");
            require(
                av_hwframe_transfer_data(f, av, 0) >= 0 && av_frame_copy_props(f, av) >= 0,
                "D3D11 hardware readback failed"
            );
            av = f;
        }
        if (av->format != AV_PIX_FMT_D3D11) {
            auto contract = kWorkingImageContract;
            contract.primaries = effects::ColorPrimaries::unknown;
            contract.transfer = effects::ColorTransfer::unknown;
            auto unpacked = FrameAccess::create(
                context, {desc.size.width, desc.size.height}, imageUsage, contract, position, timeBase
            );
            auto uploaded = software->uploadAvFrame(av);
            require(uploaded != nullptr, "Cannot upload source frame");
            unpack(*uploaded, unpacked);
            result.emplace(rhi::borrowImage(FrameAccess::image(unpacked), desc, [unpacked](auto) {}));
        }
        if (renderLease) {
            const bool hardware = hostTransfer || av->format == AV_PIX_FMT_D3D11;
            resource::applicationResources().recordTransfer(
                hardware ? decodeLease.key() : resource::DeviceKey{}, hostTransfer ? resource::Transfer::Host
                                                                      : gpuCopy    ? resource::Transfer::Copy
                                                                      : hardware
                                                                          ? resource::Transfer::Shared
                                                                          : resource::Transfer::Software
            );
        }
        return {std::move(result.value()), std::move(readback), dxgiFormat};
    }
};

TextureInput::TextureInput(
    pl_gpu gpu,
    PlaceboRenderer& renderer,
    VulkanImageContext context,
    ID3D11Device* device,
    ID3D11DeviceContext* dc
)
    : impl_(std::make_unique<Impl>(gpu, renderer, context, device, dc)) {}

TextureInput::~TextureInput() = default;

void TextureInput::beginFrame() {
    impl_->extentUses.clear();
    impl_->activeInterops.clear();
}

TextureInput::Input TextureInput::toVulkan(
    const AVFrame* av,
    const resource::DeviceLease& device,
    int64_t position,
    AVRational timeBase,
    VkExtent2D preview
) {
    return impl_->importFrame(av, device, position, timeBase, preview);
}

void TextureInput::finishFrame() {
    std::erase_if(impl_->interops, [&](const auto& entry) {
        return !impl_->activeInterops.contains(entry.first);
    });
}
} // namespace heisenberg::renderer
