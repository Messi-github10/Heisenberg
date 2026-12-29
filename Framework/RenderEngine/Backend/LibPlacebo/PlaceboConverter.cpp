#include "PlaceboConverter.hpp"
#include "PlaceboRenderer.hpp"
#include "PlaceboHDR.hpp"
extern "C" {
#include <libplacebo/shaders/custom.h>
#include <libplacebo/shaders/sampling.h>
}

#include <RenderEngine/Interop/FrameAccess.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanSync.hpp>
#include <Resources/ResourceSystem.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboGpuContext.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboSession.hpp>

extern "C" {
#include <libavutil/frame.h>
}

#include <cstring>
#include <string>
#include <vector>

namespace heisenberg::renderer {
namespace {
void require(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

pl_frame rgbFrame(pl_tex texture) {
    pl_frame frame{};
    frame.num_planes = 1;
    auto& plane = frame.planes[0];
    plane.texture = texture;
    plane.components = 4;
    for (int i = 0; i < 4; ++i) {
        plane.component_mapping[i] = i;
    }
    frame.repr.sys = PL_COLOR_SYSTEM_RGB;
    frame.repr.levels = PL_COLOR_LEVELS_FULL;
    frame.repr.alpha = PL_ALPHA_NONE;
    frame.color = pl_color_space_bt709;
    return frame;
}
} // namespace

struct PlaceboConverter::Impl {
    resource::DeviceLease lease = resource::applicationResources().videoDevice(resource::Api::Vulkan).value;
    std::shared_ptr<PlaceboGpuContext> context = resource::borrowPlaceboGpu(lease);
    pl_gpu gpu = context->plGpu();
    resource::RendererLease renderer = resource::borrowRenderer(gpu);
    RenderHardwareInterface::VulkanSync sync{context->plVulkan()->device};
    RenderHardwareInterface::VulkanSync yReady{context->plVulkan()->device};
    RenderHardwareInterface::VulkanSync uvReady{context->plVulkan()->device};
    uint64_t value{};
    uint64_t outputValue{};
    pl_tex upload{};
    pl_tex planes[3]{};
    pl_tex yuv444{};
    pl_dispatch packer{};
    bool tenBit{}, highBits{};
    std::vector<uint8_t> packed;

    ~Impl() {
        pl_dispatch_destroy(&packer);
        pl_tex_destroy(gpu, &yuv444);
        pl_tex_destroy(gpu, &upload);
        for (auto& plane : planes) {
            pl_tex_destroy(gpu, &plane);
        }
    }

    pl_frame target(int width, int height, int format, bool cpu, AVColorTransferCharacteristic trc) {
        require(
            lease && renderer && width > 0 && height > 0 && !(width & 1) && !(height & 1),
            "Invalid libplacebo conversion session or size"
        );
        highBits = format == AV_PIX_FMT_P010LE;
        tenBit = highBits || format == AV_PIX_FMT_YUV420P10LE;
        const bool semi = highBits || format == AV_PIX_FMT_NV12;
        require(tenBit || semi || format == AV_PIX_FMT_YUV420P, "Unsupported YUV target");
        require(
            !tenBit || trc == AVCOL_TRC_SMPTE2084 || trc == AVCOL_TRC_ARIB_STD_B67,
            "Ten-bit output requires PQ or HLG"
        );
        pl_frame frame{};
        frame.num_planes = semi ? 2 : 3;
        frame.repr.sys = PL_COLOR_SYSTEM_BT_709;
        frame.repr.levels = PL_COLOR_LEVELS_LIMITED;
        frame.repr.bits = {8, 8, 0};
        frame.color = pl_color_space_bt709;
        if (tenBit) {
            frame.color = trc == AVCOL_TRC_ARIB_STD_B67 ? pl_color_space_bt2020_hlg : pl_color_space_hdr10;
            frame.repr.sys = PL_COLOR_SYSTEM_BT_2020_NC;
            frame.repr.bits = {16, 16, 0};
        }

        for (int i = 0; i < frame.num_planes; ++i) {
            auto& plane = frame.planes[i];
            plane.components = i && semi ? 2 : 1;
            plane.component_mapping[0] = i;
            if (plane.components == 2) {
                plane.component_mapping[1] = 2;
            }

            pl_tex_params params{};
            params.w = i ? width / 2 : width;
            params.h = i ? height / 2 : height;
            params.format = pl_find_fmt(
                gpu, PL_FMT_UNORM, plane.components, tenBit ? 16 : 8, tenBit ? 16 : 8, PL_FMT_CAP_RENDERABLE
            );
            params.renderable = true;
            params.host_readable = cpu;
            params.blit_src = !cpu;
            require(params.format && pl_tex_recreate(gpu, &planes[i], &params), "Cannot allocate YUV plane");
            plane.texture = planes[i];
        }
        if (tenBit) {
            // A single full-resolution target avoids libplacebo's implicit
            // half-float plane split, which can collapse adjacent PQ codes.
            pl_tex_params params{};
            params.w = width;
            params.h = height;
            params.format = pl_find_fmt(
                gpu, PL_FMT_FLOAT, 4, 32, 32,
                static_cast<pl_fmt_caps>(PL_FMT_CAP_RENDERABLE | PL_FMT_CAP_SAMPLEABLE | PL_FMT_CAP_LINEAR)
            );
            params.sampleable = params.renderable = true;
            require(
                params.format && pl_tex_recreate(gpu, &yuv444, &params),
                "Cannot allocate full precision YUV texture"
            );
        }
        pl_frame_set_chroma_location(&frame, PL_CHROMA_CENTER);
        return frame;
    }

    // Round after 4:2:0 filtering, before writing R16/RG16 UNORM. A bare UNORM
    // store would leave fractional codes in the six padding bits of P010.
    bool pack(int count) {
        if (!packer) {
            packer = pl_dispatch_create(nullptr, gpu);
        }
        if (!packer) {
            return false;
        }
        pl_dispatch_reset_frame(packer);
        for (int i = 0; i < count; ++i) {
            auto shader = pl_dispatch_begin(packer);
            pl_sample_src sample{};
            sample.tex = yuv444;
            sample.new_w = planes[i]->params.w;
            sample.new_h = planes[i]->params.h;
            // A centred sample per 2x2 block averages U and V before rounding.
            // Luma stays at full resolution. Hardware consumes interleaved UV.
            const bool filtered =
                i ? pl_shader_sample_bilinear(shader, &sample) : pl_shader_sample_nearest(shader, &sample);
            pl_custom_shader quantize{};
            quantize.input = quantize.output = PL_SHADER_SIG_COLOR;
            const std::string swizzle = !i ? "rrrr" : highBits ? "gbgb" : i == 1 ? "gggg" : "bbbb";
            const auto body = "color = clamp(round(color." + swizzle + " * (65535.0/64.0)),0.0,1023.0)" +
                              (highBits ? " * (64.0/65535.0);" : " / 65535.0;");
            quantize.body = body.c_str();
            if (!filtered || !pl_shader_custom(shader, &quantize)) {
                pl_dispatch_abort(packer, &shader);
                return false;
            }
            pl_dispatch_params dispatch{};
            dispatch.shader = &shader;
            dispatch.target = planes[i];
            if (!pl_dispatch_finish(packer, &dispatch)) {
                return false;
            }
        }
        return true;
    }

    bool render(pl_tex rgb, pl_frame dst, VideoOutput video = {}, bool adaptSrgb = false) {
        auto src = rgbFrame(rgb);
        const int count = dst.num_planes;
        if (tenBit) {
            dst.num_planes = 1;
            auto& plane = dst.planes[0];
            plane.texture = yuv444;
            plane.components = 3;
            for (int i = 0; i < 3; ++i) {
                plane.component_mapping[i] = i;
            }
        }
        bool ok;
        if (video.enabled) {
            src.color = normalizedVideo();
            if (!tenBit) {
                dst.color.transfer = PL_COLOR_TRC_GAMMA24;
            }
            ok = renderVideo(renderer.get(), src, dst, PlaceboPass::Export, video);
        } else {
            if (adaptSrgb) {
                src.color = pl_color_space_srgb;
                dst.color.transfer = PL_COLOR_TRC_GAMMA24;
            } else {
                src.color = dst.color;
            }
            ok = PlaceboRenderer::render(renderer.get(), &src, &dst, PlaceboPass::Export);
        }
        return ok && (!tenBit || pack(count));
    }

    void hold(pl_tex tex, VkImageLayout layout, uint32_t family, vulkan::VulkanSyncPoint ready) {
        pl_vulkan_hold_params params{};
        params.tex = tex;
        params.layout = layout;
        params.qf = family;
        params.semaphore = {ready.semaphore, ready.value};
        if (!pl_vulkan_hold_ex(gpu, &params)) {
            pl_gpu_finish(gpu);
            throw std::runtime_error("Cannot return libplacebo image to Vulkan");
        }
    }

    vulkan::VulkanSyncPoint submit(const RenderedFrame& input, const pl_frame& dst) {
        require(
            input && FrameAccess::deviceContext(input).device == context->plVulkan()->device,
            "Conversion input device mismatch"
        );
        const auto video = input.outputSelectionMetadata().video;
        require(!tenBit || video.enabled, "Cannot export HDR from an SDR preview");
        const auto encoding = !tenBit                                  ? color::SurfaceEncoding::Sdr
                              : dst.color.transfer == PL_COLOR_TRC_HLG ? color::SurfaceEncoding::Hlg
                                                                       : color::SurfaceEncoding::Pq;
        const auto branch = input.colorPlan().adapt(encoding, true);
        const auto image = FrameAccess::image(input);
        require(image.contract == input.colorPlan().contract(), "Export input contract mismatch");
        pl_vulkan_wrap_params wrap{};
        wrap.image = image.image;
        wrap.width = image.extent.width;
        wrap.height = image.extent.height;
        wrap.format = image.vkFormat;
        wrap.usage = image.usage;
        auto tex = pl_vulkan_wrap(gpu, &wrap);
        require(tex, "Cannot wrap export image");

        pl_vulkan_release_params release{};
        release.tex = tex;
        release.layout = image.layout;
        release.qf = image.queueFamilyIndex;
        release.semaphore = {image.ready.semaphore, image.ready.value};
        pl_vulkan_release_ex(gpu, &release);
        const bool ok = render(tex, dst, video, branch.front().transform == color::Transform::AdaptDisplay);
        const vulkan::VulkanSyncPoint returned{sync.timeline, ++value};
        try {
            hold(tex, image.layout, image.queueFamilyIndex, returned);
        } catch (...) {
            pl_tex_destroy(gpu, &tex);
            throw;
        }
        pl_tex_destroy(gpu, &tex);
        if (!ok) {
            pl_gpu_finish(gpu);
            throw std::runtime_error("libplacebo RGB to YUV conversion failed");
        }
        return returned;
    }

    void readPlanes(const pl_frame& src, AVFrame& dst) {
        require(av_frame_is_writable(&dst), "YUV download target is not writable");
        for (int i = 0; i < src.num_planes; ++i) {
            require(
                dst.data[i] &&
                    dst.linesize[i] >= planes[i]->params.w * src.planes[i].components * (tenBit ? 2 : 1),
                "Invalid YUV plane stride"
            );
            pl_tex_transfer_params transfer{};
            transfer.tex = planes[i];
            transfer.ptr = dst.data[i];
            transfer.row_pitch = dst.linesize[i];
            require(pl_tex_download(gpu, &transfer), "Cannot download converted YUV plane");
        }
    }
};

PlaceboConverter::PlaceboConverter() : impl_(std::make_unique<Impl>()) {}

PlaceboConverter::~PlaceboConverter() = default;

void PlaceboConverter::download(const RenderedFrame& input, AVFrame& dst) {
    const auto target = impl_->target(dst.width, dst.height, dst.format, true, dst.color_trc);
    const auto returned = impl_->submit(input, target);
    try {
        // The host downloads already block. Allow them to queue immediately,
        // then verify the source layout has been returned before releasing it.
        impl_->readPlanes(target, dst);
        if (impl_->sync.completed() < returned.value) {
            pl_gpu_flush(impl_->gpu);
            impl_->sync.wait(returned.value);
        }
    } catch (...) {
        pl_gpu_finish(impl_->gpu);
        throw;
    }
}

void PlaceboConverter::nv12(const RenderedFrame& input, int width, int height, const CopyPlanes& copy) {
    semiPlanar(input, width, height, AVCOL_TRC_BT709, copy);
}

void PlaceboConverter::semiPlanar(
    const RenderedFrame& input,
    int width,
    int height,
    AVColorTransferCharacteristic trc,
    const CopyPlanes& copy
) {
    auto& s = *impl_;
    require(input && copy, "Missing semi-planar source or consumer");
    const auto target =
        s.target(width, height, trc == AVCOL_TRC_BT709 ? AV_PIX_FMT_NV12 : AV_PIX_FMT_P010LE, false, trc);
    const auto family = FrameAccess::deviceContext(input).queueFamilyIndex;
    const auto returned = s.submit(input, target);
    const auto layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    vulkan::VulkanImageRef images[2]{};
    ++s.outputValue;
    images[0].ready = {s.yReady.timeline, s.outputValue};
    images[1].ready = {s.uvReady.timeline, s.outputValue};
    int held = 0;
    auto release = [&] {
        while (held) {
            pl_vulkan_release_params params{};
            params.tex = s.planes[--held];
            params.layout = layout;
            params.qf = family;
            pl_vulkan_release_ex(s.gpu, &params);
        }
    };
    try {
        for (; held < 2; ++held) {
            auto& image = images[held];
            auto tex = s.planes[held];
            image.image = pl_vulkan_unwrap(s.gpu, tex, &image.vkFormat, &image.usage);
            require(image.image != VK_NULL_HANDLE, "Cannot unwrap encoder input plane");
            image.layout = layout;
            image.queueFamilyIndex = family;
            image.extent = {uint32_t(tex->params.w), uint32_t(tex->params.h)};
            s.hold(tex, layout, family, image.ready);
        }
        pl_gpu_flush(s.gpu);
        copy(images[0], images[1], returned);
    } catch (...) {
        pl_gpu_finish(s.gpu);
        release();
        throw;
    }
    release();
}

void PlaceboConverter::convert(const AVFrame& rgb, AVFrame& dst) {
    auto& s = *impl_;
    const auto target = s.target(dst.width, dst.height, dst.format, true, dst.color_trc);
    const bool half = rgb.format == AV_PIX_FMT_RGBAF16;
    const bool floating = half || rgb.format == AV_PIX_FMT_RGBAF32;
    const int bits = half ? 16 : floating ? 32 : 8;
    const int pixelBytes = 4 * bits / 8;
    pl_tex_params params{};
    params.w = rgb.width;
    params.h = rgb.height;
    params.sampleable = params.host_writable = true;
    params.format =
        pl_find_fmt(s.gpu, floating ? PL_FMT_FLOAT : PL_FMT_UNORM, 4, bits, bits, PL_FMT_CAP_SAMPLEABLE);
    require(params.format && pl_tex_recreate(s.gpu, &s.upload, &params), "Cannot allocate RGB upload");

    pl_tex_transfer_params transfer{};
    transfer.tex = s.upload;
    transfer.ptr = rgb.data[0];
    transfer.row_pitch = rgb.linesize[0];
    // Vulkan RGB24 support is optional. Pad the upload without changing RGB values.
    if (rgb.format == AV_PIX_FMT_RGB24 || rgb.linesize[0] % pixelBytes) {
        transfer.row_pitch = size_t(rgb.width) * pixelBytes;
        s.packed.resize(transfer.row_pitch * rgb.height, 255);
        for (int y = 0; y < rgb.height; ++y) {
            auto* out = s.packed.data() + y * transfer.row_pitch;
            auto* in = rgb.data[0] + size_t(y) * rgb.linesize[0];
            if (rgb.format == AV_PIX_FMT_RGB24) {
                for (int x = 0; x < rgb.width; ++x) {
                    std::memcpy(out + 4 * x, in + 3 * x, 3);
                }
            } else {
                std::memcpy(out, in, transfer.row_pitch);
            }
        }
        transfer.ptr = s.packed.data();
    }
    require(
        pl_tex_upload(s.gpu, &transfer) && s.render(s.upload, target),
        "libplacebo RGB upload or conversion failed"
    );
    s.readPlanes(target, dst);
}
} // namespace heisenberg::renderer
