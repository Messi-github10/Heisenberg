#include "PlaceboConverter.hpp"
#include "PlaceboRenderer.hpp"

#include <RenderEngine/Interop/FrameAccess.hpp>
#include <RenderEngine/RenderHardwareInterface/Driver/VulkanDriver/VulkanSync.hpp>
#include <Resources/ResourceSystem.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboGpuContext.hpp>
#include <Resources/Runtime/LibPlacebo/PlaceboSession.hpp>

extern "C" {
#include <libavutil/frame.h>
}

#include <cstring>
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
    std::vector<uint8_t> packed;

    ~Impl() {
        pl_tex_destroy(gpu, &upload);
        for (auto& plane : planes) {
            pl_tex_destroy(gpu, &plane);
        }
    }

    pl_frame target(int width, int height, int format, bool cpu) {
        require(
            lease && renderer && width > 0 && height > 0 && !(width & 1) && !(height & 1),
            "Invalid libplacebo conversion session or size"
        );
        require(format == AV_PIX_FMT_NV12 || format == AV_PIX_FMT_YUV420P, "Unsupported YUV target");
        pl_frame frame{};
        frame.num_planes = format == AV_PIX_FMT_NV12 ? 2 : 3;
        frame.repr.sys = PL_COLOR_SYSTEM_BT_709;
        frame.repr.levels = PL_COLOR_LEVELS_LIMITED;
        frame.repr.bits = {8, 8, 0};
        frame.color = pl_color_space_bt709;

        for (int i = 0; i < frame.num_planes; ++i) {
            auto& plane = frame.planes[i];
            plane.components = i && format == AV_PIX_FMT_NV12 ? 2 : 1;
            plane.component_mapping[0] = i;
            if (plane.components == 2) {
                plane.component_mapping[1] = 2;
            }

            pl_tex_params params{};
            params.w = i ? width / 2 : width;
            params.h = i ? height / 2 : height;
            params.format = pl_find_fmt(gpu, PL_FMT_UNORM, plane.components, 8, 8, PL_FMT_CAP_RENDERABLE);
            params.renderable = true;
            params.host_readable = cpu;
            params.blit_src = !cpu;
            require(params.format && pl_tex_recreate(gpu, &planes[i], &params), "Cannot allocate YUV plane");
            plane.texture = planes[i];
        }
        pl_frame_set_chroma_location(&frame, PL_CHROMA_CENTER);
        return frame;
    }

    bool render(pl_tex rgb, const pl_frame& dst) {
        // OCIO already applied the output transform. Keep both ends in the same transfer space.
        const auto src = rgbFrame(rgb);
        return PlaceboRenderer::render(renderer.get(), &src, &dst, PlaceboPass::Export);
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
        const auto image = FrameAccess::image(input);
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
        const bool ok = render(tex, dst);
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
                dst.data[i] && dst.linesize[i] >= planes[i]->params.w * src.planes[i].components,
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
    const auto target = impl_->target(dst.width, dst.height, dst.format, true);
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
    auto& s = *impl_;
    require(input && copy, "Missing NV12 source or consumer");
    const auto target = s.target(width, height, AV_PIX_FMT_NV12, false);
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
            require(image.image != VK_NULL_HANDLE, "Cannot unwrap NV12 plane");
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
    const auto target = s.target(dst.width, dst.height, dst.format, true);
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
