#pragma once
#include <RenderEngine/RenderHardwareInterface/DriverApi/DriverEnums.hpp>

namespace heisenberg::effects {

using ImageType = RenderHardwareInterface::Format;
enum class ColorPrimaries : int32_t {
    unknown      = 0,
    bt601_525    = 1,
    bt601_625    = 2,
    bt709        = 3,
    bt470m       = 4,
    ebu_3213     = 5,
    bt2020       = 6,
    apple        = 7,
    adobe        = 8,
    pro_photo    = 9,
    cie_1931     = 10,
    dci_p3       = 11,
    display_p3   = 12,
    v_gamut      = 13,
    s_gamut      = 14,
    film_c       = 15,
    aces_ap0     = 16,
    aces_ap1     = 17,
    count        = 18,
};

enum class ColorTransfer : int32_t {
    unknown   = 0,
    bt1886    = 1,
    srgb      = 2,
    linear    = 3,
    gamma18   = 4,
    gamma20   = 5,
    gamma22   = 6,
    gamma24   = 7,
    gamma26   = 8,
    gamma28   = 9,
    pro_photo = 10,
    st428     = 11,
    pq        = 12,
    hlg       = 13,
    v_log     = 14,
    s_log1    = 15,
    s_log2    = 16,
    scrgb     = 17,
    acescct   = 18,
    count     = 19,
};

enum class AlphaMode : int32_t {
    unknown       = 0,
    independent   = 1,
    premultiplied = 2,
    none          = 3,
    count         = 4,
    straight      = independent,
};

struct GraphImageContract {
    ImageType format = ImageType::RGBA16F;
    ColorPrimaries primaries = ColorPrimaries::unknown;
    ColorTransfer transfer = ColorTransfer::unknown;
    AlphaMode alpha = AlphaMode::unknown;
    constexpr bool operator==(const GraphImageContract&) const = default;
};

inline constexpr GraphImageContract kWorkingImageContract{
    ImageType::RGBA16F, ColorPrimaries::aces_ap1, ColorTransfer::linear, AlphaMode::straight
};

} // namespace heisenberg::effects
