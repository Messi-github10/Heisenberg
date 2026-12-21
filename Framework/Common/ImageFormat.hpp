#pragma once
#include <cstdint>
#include <string_view>

namespace heisenberg::media {

enum class PixelLayout {
    B8G8R8A8_UNORM,
    R16G16B16A16_SFLOAT,
    R16_UNORM,
    R32G32B32A32_SFLOAT,
    R32_SFLOAT,
    R32_UINT,
    R8G8B8A8_UNORM,
    R8_UNORM,
    UNDEFINED
};

using FormatId = int32_t;

enum class ImageType : int32_t {
    none = 0,
    start = 1000,

    // Planar YUV and gray formats.
    yuv444p,
    yuv420p,
    y8,
    y16,
    uyvy,
    nv12,
    p010,

    // Packed RGB/BGR formats.
    argb,
    bgra,
    abgr,
    rgba,
    bgr24,
    rgb24,
    x2rgb10,
    x2bgr10,
    rgbaf16,
    zero_rgb,
    bgr0,
    zero_bgr,
    rgb0,
    rgba64,
    rgb565,
    pal8,

    // Hardware-accelerated formats.
    vdpau,
    d3d11,
    dxva2,
    mmal,
    mediacodec,
    cuda,

    // MPV-specific descriptor table base and processing formats.
    cust_base,
    yap8,
    yap16,
    yapf,
    yuv444pf,
    yuv444apf,
    yuv420pf,
    yuv420apf,
    yuv422pf,
    yuv422apf,
    yuv440pf,
    yuv440apf,
    yuv410pf,
    yuv410apf,
    yuv411pf,
    yuv411apf,

    // Fringe formats used for RGB repacking.
    y1,
    gbrp1,
    gbrp2,
    gbrp3,
    gbrp4,
    gbrp5,
    gbrp6,

    // Additional hardware-accelerated formats.
    vdpau_output,
    vaapi,
    videotoolbox,
    vulkan,
    drmprime,

    // Project-specific formats not present in MPV's base list.
    heisenberg_rgba32f,
    heisenberg_r32f,
    heisenberg_rgba32,
    heisenberg_r32,

    // Generic pass-through of AV_PIX_FMT_* values.
    avpixfmt_start,
    avpixfmt_end = avpixfmt_start + 500,
    end,

    // Existing project names retained as compatibility aliases.
    other   = none,
    r8      = y8,
    r16     = y16,
    rgba8   = rgba,
    bgra8   = bgra,
    rgb8    = rgb24,
    bgr8    = bgr24,
    rgba16f = rgbaf16,
    rgba32f = heisenberg_rgba32f,
    r32f    = heisenberg_r32f,
    rgba32  = heisenberg_rgba32,
    r32     = heisenberg_r32,
};

constexpr FormatId toFormatId(ImageType type) noexcept {
    return static_cast<FormatId>(type);
}

constexpr bool isPrivateFormat(FormatId id) noexcept {
    return id >= toFormatId(ImageType::start) &&
           id <  toFormatId(ImageType::avpixfmt_start);
}

constexpr bool isFFmpegFormat(FormatId id) noexcept {
    return id >= toFormatId(ImageType::avpixfmt_start) &&
           id <  toFormatId(ImageType::avpixfmt_end);
}

// AV_PIX_FMT_NONE is -1. Invalid values are represented by ImageType::none.
constexpr FormatId formatIdFromFFmpeg(int32_t pixelFormat) noexcept {
    constexpr FormatId begin = toFormatId(ImageType::avpixfmt_start);
    constexpr FormatId end = toFormatId(ImageType::avpixfmt_end);
    return pixelFormat >= 0 && pixelFormat < (end - begin)
        ? begin + pixelFormat
        : toFormatId(ImageType::none);
}

// Returns -1 for non-FFmpeg handles, matching AV_PIX_FMT_NONE without making
// this common header depend on FFmpeg headers.
constexpr int32_t formatIdToFFmpeg(FormatId id) noexcept {
    constexpr FormatId begin = toFormatId(ImageType::avpixfmt_start);
    return isFFmpegFormat(id) ? id - begin : -1;
}

enum ImageFormatFlags : uint32_t {
    kFormatHasComponents = 1u << 0,
    kFormatBytes         = 1u << 1,
    kFormatByteAligned   = 1u << 2,
    kFormatAlpha         = 1u << 3,
    kFormatColorYuv      = 1u << 4,
    kFormatColorRgb      = 1u << 5,
    kFormatTypeUint      = 1u << 6,
    kFormatTypeFloat     = 1u << 7,
    kFormatTypeHardware  = 1u << 8,
    kFormatGray          = 1u << 9,
};

struct ImageFormatComponentDesc {
    uint8_t plane  = 0;
    uint8_t offset = 0;
    uint8_t size   = 0;
    int8_t  pad    = 0;
};

struct ImageFormatDesc {
    FormatId id = toFormatId(ImageType::none);
    const char* name = nullptr;
    PixelLayout layout = PixelLayout::UNDEFINED;
    uint32_t flags = 0;
    int8_t numPlanes = 0;
    int8_t chromaXs = 0;
    int8_t chromaYs = 0;
    int8_t alignX = 1;
    int8_t alignY = 1;
    int16_t bpp[4] = {};
    int8_t xs[4] = {};
    int8_t ys[4] = {};
    ImageFormatComponentDesc components[4] = {};
};

struct ImageFormat {
    int32_t width = 0, height = 0;
    FormatId format = toFormatId(ImageType::none);
    bool operator==(const ImageFormat&) const = default;
};
struct VideoFormat {
    int32_t width = 0, height = 0, fps = 0;
    FormatId format = toFormatId(ImageType::none);
    ImageFormat image() const { return {width,height,format}; }
};

FormatId imageFormatFromName(std::string_view name);
const char* imageFormatName(FormatId id);
FormatId imageFormatFromAvPixelFormat(int32_t pixelFormat);
int32_t imageFormatToAvPixelFormat(FormatId id);
FormatId imageFormatFromPixelLayout(PixelLayout layout);
PixelLayout imageFormatToPixelLayout(FormatId id);
ImageFormatDesc imageFormatGetDesc(FormatId id);

} // namespace heisenberg::media
