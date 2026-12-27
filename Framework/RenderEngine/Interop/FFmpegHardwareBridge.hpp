#pragma once

#include <Common/VideoDeviceIdentity.hpp>
#include <Resources/Device/DeviceManager.hpp>

struct AVBufferRef;
struct AVFrame;
struct AVHWFramesContext;

namespace heisenberg::video_device {
VideoDeviceIdentity identity(const resource::DeviceLease&);
AVBufferRef* wrap(const resource::DeviceLease&, bool decode);
bool supportsDimensions(int width, int height);
void configureDecodePool(AVHWFramesContext&);
uint64_t decodeLimit(const resource::DeviceLease&, uint64_t reservedBytes);
bool validateFrame(const resource::DeviceLease&, const AVFrame&);
bool matchesAdapter(AVBufferRef*, uint64_t id);
} // namespace heisenberg::video_device

namespace heisenberg::video_device {
// Optional bridge for native transfers backed by an FFmpeg hardware device.
struct HardwareDeviceProvider {
    virtual ~HardwareDeviceProvider() = default;
    virtual AVBufferRef* refDevice() const = 0;
};
} // namespace heisenberg::video_device
