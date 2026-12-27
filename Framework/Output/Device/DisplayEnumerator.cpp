#include <Output/OutputSystem.hpp>

#include <windows.h>

namespace heisenberg::output {
std::vector<DisplayInfo> OutputSystem::displays() {
    std::vector<DisplayInfo> result;
    for (DWORD i = 0;; ++i) {
        DISPLAY_DEVICEW display{sizeof(DISPLAY_DEVICEW)};
        if (!EnumDisplayDevicesW(nullptr, i, &display, 0)) {
            break;
        }
        if (!(display.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) {
            continue;
        }
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (!EnumDisplaySettingsW(display.DeviceName, ENUM_CURRENT_SETTINGS, &mode)) {
            continue;
        }
        result.push_back(
            {display.DeviceName, int(mode.dmPosition.x), int(mode.dmPosition.y), int(mode.dmPelsWidth),
             int(mode.dmPelsHeight), mode.dmDisplayFrequency > 1 ? unsigned(mode.dmDisplayFrequency) : 0u,
             (display.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0}
        );
    }
    return result;
}
} // namespace heisenberg::output
