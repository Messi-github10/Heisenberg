#include <Output/OutputSystem.hpp>

#include "AudioEndpoint.hpp"

namespace heisenberg::output {
std::vector<AudioDeviceInfo> OutputSystem::audioDevices() {
    auto raw = std::make_unique<ma_context>();
    if (ma_context_init(nullptr, 0, nullptr, raw.get()) != MA_SUCCESS) {
        return {};
    }
    std::shared_ptr<ma_context> context(raw.release(), [](ma_context* ctx) {
        ma_context_uninit(ctx);
        delete ctx;
    });
    ma_device_info* devices = nullptr;
    ma_uint32 count = 0;
    if (ma_context_get_devices(context.get(), &devices, &count, nullptr, nullptr) != MA_SUCCESS) {
        return {};
    }
    std::vector<AudioDeviceInfo> result;
    result.reserve(count);
    for (ma_uint32 i = 0; i < count; ++i) {
        const auto& device = devices[i];
        auto endpoint = std::make_shared<AudioEndpoint>(AudioEndpoint{context, device.id});
        result.push_back({device.name, device.isDefault != 0, std::move(endpoint)});
    }
    return result;
}
} // namespace heisenberg::output
