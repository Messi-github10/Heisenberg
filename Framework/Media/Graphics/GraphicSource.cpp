#include "GraphicSource.hpp"

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <stdexcept>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

namespace heisenberg::graphics {
namespace {
using Frame = std::shared_ptr<AVFrame>;

Frame allocate(int w = 0, int h = 0, AVPixelFormat fmt = AV_PIX_FMT_NONE) {
    Frame f(av_frame_alloc(), [](auto* p) { av_frame_free(&p); });
    if (!f) {
        throw std::bad_alloc();
    }
    if (fmt != AV_PIX_FMT_NONE) {
        f->width = w;
        f->height = h;
        f->format = fmt;
        if (av_frame_get_buffer(f.get(), 32) < 0) {
            throw std::runtime_error("Cannot allocate graphic");
        }
    }
    return f;
}

std::string extension(const std::string& path) {
    auto ext = std::filesystem::u8path(path).extension().u8string();
    std::string result(ext.begin(), ext.end());
    std::ranges::transform(result, result.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return result;
}

Frame unpackStill(Frame input) {
    const auto format = static_cast<AVPixelFormat>(input->format);
    const auto* desc = av_pix_fmt_desc_get(format);
    if (!desc) {
        throw std::runtime_error("Unknown still pixel format");
    }
    // Leave native YUV to the same range/chroma/matrix unpacker used by
    // moving pictures. Only repack RGB, gray and paletted image layouts.
    if (format == AV_PIX_FMT_RGBA || format == AV_PIX_FMT_RGBAF32 ||
        (!(desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL)) && desc->nb_components >= 3)) {
        return input;
    }
    const int w = input->width, h = input->height;
    const bool high = desc->comp[0].depth > 8;
    auto out = allocate(w, h, high ? AV_PIX_FMT_RGBAF32 : AV_PIX_FMT_RGBA);
    if (av_frame_copy_props(out.get(), input.get()) < 0) {
        throw std::bad_alloc();
    }
    if (!high) {
        std::unique_ptr<SwsContext, decltype(&sws_freeContext)> convert(
            sws_getContext(w, h, format, w, h, AV_PIX_FMT_RGBA, SWS_POINT, nullptr, nullptr, nullptr),
            sws_freeContext
        );
        if (!convert ||
            sws_scale(convert.get(), input->data, input->linesize, 0, h, out->data, out->linesize) != h) {
            throw std::runtime_error("Cannot unpack image components");
        }
    } else {
        // Extract the native integer codes or IEEE floats, including negative
        // EXR samples. No 8-bit or normalized-integer intermediate for HDR.
        std::vector<uint32_t> line(w);
        const uint8_t* planes[]{input->data[0], input->data[1], input->data[2], input->data[3]};
        const bool fp = (desc->flags & AV_PIX_FMT_FLAG_FLOAT) != 0;
        for (int y = 0; y < h; ++y) {
            auto* dst = reinterpret_cast<float*>(out->data[0] + y * out->linesize[0]);
            for (int c = 0; c < 4; ++c) {
                const int component =
                    c == 3 ? (desc->flags & AV_PIX_FMT_FLAG_ALPHA ? desc->nb_components - 1 : -1)
                    : desc->nb_components < 3 ? 0
                                              : c;
                if (component < 0) {
                    for (int x = 0; x < w; ++x) {
                        dst[x * 4 + c] = 1;
                    }
                    continue;
                }
                const int bits = desc->comp[component].depth;
                if ((fp && bits != 32) || (!fp && bits > 16)) {
                    throw std::runtime_error("Unsupported graphic depth");
                }
                av_read_image_line2(
                    line.data(), planes, input->linesize, desc, 0, y, component, w, 0, sizeof(uint32_t)
                );
                const float scale = fp ? 1.f : 1.f / ((1u << bits) - 1);
                for (int x = 0; x < w; ++x) {
                    dst[x * 4 + c] = fp ? std::bit_cast<float>(line[x]) : line[x] * scale;
                }
            }
        }
    }
    out->colorspace = AVCOL_SPC_RGB;
    out->color_range = AVCOL_RANGE_JPEG;
    return out;
}

std::wstring wide(const std::string& text) {
    if (text.empty() || text.size() > 65536) {
        throw std::invalid_argument("Invalid title or font length");
    }
    int length =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), nullptr, 0);
    if (!length) {
        throw std::invalid_argument("Invalid UTF-8 title");
    }
    std::wstring result(length, L' ');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), result.data(), length);
    return result;
}

struct GdiSession {
    ULONG_PTR token{};

    GdiSession() {
        Gdiplus::GdiplusStartupInput startup;
        if (Gdiplus::GdiplusStartup(&token, &startup, nullptr) != Gdiplus::Ok) {
            throw std::runtime_error("Cannot start text rasterizer");
        }
    }

    ~GdiSession() {
        Gdiplus::GdiplusShutdown(token);
    }
};
} // namespace

bool isStillPath(const std::string& path) {
    const auto ext = extension(path);
    for (auto suffix : {".png", ".jpg", ".jpeg", ".webp", ".bmp", ".tif", ".tiff", ".exr"}) {
        if (ext == suffix) {
            return true;
        }
    }
    return false;
}

std::shared_ptr<VideoFrame> loadImage(const std::string& path) {
    AVFormatContext* native = nullptr;
    if (avformat_open_input(&native, path.c_str(), nullptr, nullptr) < 0) {
        throw std::runtime_error("Cannot open still image: " + path);
    }
    auto file = std::shared_ptr<AVFormatContext>(native, [](auto* p) { avformat_close_input(&p); });
    if (avformat_find_stream_info(native, nullptr) < 0) {
        throw std::runtime_error("Cannot probe image");
    }
    const AVCodec* codec = nullptr;
    int stream = av_find_best_stream(native, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (stream < 0 || !codec) {
        throw std::runtime_error("Missing still decoder");
    }
    auto* parameters = native->streams[stream]->codecpar;
    auto decoder = std::shared_ptr<AVCodecContext>(avcodec_alloc_context3(codec), [](auto* p) {
        avcodec_free_context(&p);
    });
    if (!decoder || avcodec_parameters_to_context(decoder.get(), parameters) < 0 ||
        avcodec_open2(decoder.get(), codec, nullptr) < 0) {
        throw std::runtime_error("Cannot initialize still decoder");
    }
    auto packet = std::shared_ptr<AVPacket>(av_packet_alloc(), [](auto* p) { av_packet_free(&p); });
    if (!packet) {
        throw std::bad_alloc();
    }
    auto frame = allocate();
    for (;;) {
        av_packet_unref(packet.get());
        const bool end = av_read_frame(native, packet.get()) < 0;
        if (!end && packet->stream_index != stream) {
            continue;
        }
        if (avcodec_send_packet(decoder.get(), end ? nullptr : packet.get()) < 0) {
            throw std::runtime_error("Invalid image packet");
        }
        const auto received = avcodec_receive_frame(decoder.get(), frame.get());
        if (received == 0) {
            break;
        }
        if (end || received != AVERROR(EAGAIN)) {
            throw std::runtime_error("Cannot decode still image");
        }
    }
    auto defaults = streamColor(*parameters);
    auto& spec = defaults.spec;
    const bool exr = extension(path) == ".exr";
    if (spec.colorPrimaries == AVCOL_PRI_UNSPECIFIED) {
        spec.colorPrimaries = AVCOL_PRI_BT709;
    }
    if (spec.colorTransfer == AVCOL_TRC_UNSPECIFIED) {
        spec.colorTransfer = exr ? AVCOL_TRC_LINEAR : AVCOL_TRC_IEC61966_2_1;
    }
    frame = unpackStill(std::move(frame));
    const auto* desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame->format));
    if (desc->flags & AV_PIX_FMT_FLAG_RGB) {
        frame->colorspace = AVCOL_SPC_RGB;
        frame->color_range = AVCOL_RANGE_JPEG;
    }
    frame->pts = 0;
    frame->time_base = {1, 1};
    return VideoFrame::decoded(std::move(frame), defaults, stream, 0);
}

std::shared_ptr<VideoFrame> rasterizeTitle(const Clip& clip, int width, int height) {
    if (!clip.textContent || width <= 0 || height <= 0) {
        throw std::invalid_argument("Invalid title geometry");
    }
    const auto text = wide(*clip.textContent);
    const auto style = clip.textStyle.value_or(JsonValue::object());
    const auto name = wide(style.value("fontFamily", std::string("Microsoft YaHei UI")));
    const bool subtitle = clip.mediaType == ClipType::Subtitle;
    const float size = style.value("fontSize", height * (subtitle ? 0.065f : 0.1f));
    if (!(size > 0 && size <= 16384)) {
        throw std::invalid_argument("Invalid title font size");
    }
    const auto rgb = style.value("color", std::string("#FFFFFF"));
    if (rgb.size() != 7 || rgb[0] != '#' ||
        rgb.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) {
        throw std::invalid_argument("Title color must be #RRGGBB");
    }
    const auto color = std::stoul(rgb.substr(1), nullptr, 16);
    GdiSession session;
    using namespace Gdiplus;
    Bitmap mask(width, height, PixelFormat32bppARGB);
    const FontFamily family(name.c_str());
    Font font(
        family.IsAvailable() ? &family : FontFamily::GenericSansSerif(), size, FontStyleRegular, UnitPixel
    );
    StringFormat format;
    format.SetAlignment(StringAlignmentCenter);
    format.SetLineAlignment(subtitle ? StringAlignmentFar : StringAlignmentCenter);
    SolidBrush brush(Color(255, 255, 255, 255));
    {
        Graphics painter(&mask);
        painter.Clear(Color(0, 0, 0, 0));
        painter.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        RectF area(width * .04f, height * .05f, width * .92f, height * .9f);
        if (painter.DrawString(text.data(), int(text.size()), &font, area, &format, &brush) != Ok) {
            throw std::runtime_error("Cannot render title");
        }
    }
    auto image = allocate(width, height, AV_PIX_FMT_RGBA);
    Rect rect(0, 0, width, height);
    BitmapData data{};
    if (mask.LockBits(&rect, ImageLockModeRead, PixelFormat32bppARGB, &data) != Ok) {
        throw std::runtime_error("Cannot read title coverage");
    }
    // Coverage only. Keep RGB straight while converting to linear, and
    // premultiply before affine filtering exactly as for video layers.
    for (int y = 0; y < height; ++y) {
        const auto* src = static_cast<uint8_t*>(data.Scan0) + y * data.Stride;
        auto* dst = image->data[0] + y * image->linesize[0];
        for (int x = 0; x < width; ++x) {
            dst[4 * x] = uint8_t(color >> 16);
            dst[4 * x + 1] = uint8_t(color >> 8);
            dst[4 * x + 2] = uint8_t(color);
            dst[4 * x + 3] = src[4 * x + 3];
        }
    }
    mask.UnlockBits(&data);
    image->color_primaries = AVCOL_PRI_BT709;
    image->color_trc = AVCOL_TRC_IEC61966_2_1;
    image->color_range = AVCOL_RANGE_JPEG;
    image->colorspace = AVCOL_SPC_RGB;
    image->pts = 0;
    image->time_base = {1, 1};
    return VideoFrame::decoded(std::move(image), {}, 0, 0);
}
} // namespace heisenberg::graphics
