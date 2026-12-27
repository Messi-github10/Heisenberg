#include "D3D11Context.hpp"

#include <atomic>
#include <stdexcept>

#include <Utiles/Logger/Logger.hpp>

#include <windows.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <d3d10.h>
#include <dxgi.h>
#include <dxgi1_2.h>

#include <cstring>
#include <mutex>

namespace heisenberg::renderer {

struct D3D11Context::Impl {
    mutable std::mutex mutex;
    std::optional<uint64_t> target;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    bool tier2 = false;
    bool created = false;
    uint64_t generation = 0, adapter = 0;

    void release() {
        if (context) {
            context->Release();
            context = nullptr;
        }
        if (device) {
            device->Release();
            device = nullptr;
        }
        tier2 = false;
        created = false;
    }
};

D3D11Context& D3D11Context::instance() {
    static D3D11Context context;
    return context;
}

D3D11Context::D3D11Context(std::optional<uint64_t> adapter, uint64_t generation)
    : impl_(std::make_unique<Impl>()) {
    impl_->target = adapter;
    impl_->generation = generation - 1;
}

std::recursive_mutex& D3D11Context::access(ID3D11Device* device) {
    // The lock is stable for the lifetime of every COM reference, including
    // late FFmpeg frame releases and external renderer imports.
    static std::recursive_mutex locks[97];
    return locks[(reinterpret_cast<uintptr_t>(device) >> 4) % 97];
}

D3D11Context::~D3D11Context() {
    impl_->release();
}

void D3D11Context::createDevice(bool replace) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->created) {
        if (!replace && SUCCEEDED(impl_->device->GetDeviceRemovedReason())) {
            return;
        }
        impl_->release();
    }
    impl_->adapter = 0;
    ++impl_->generation;
    impl_->release();

    // Do not enable the D3D11 SDK debug layer by default.  FFmpeg's D3D11VA
    // backend uses the externally supplied device from a worker thread, and
    // some Windows/SDK-layer combinations can raise an access violation in
    // D3D11SDKLayers.dll while av_hwdevice_ctx_init() configures that device.
    // Opt in explicitly when diagnosing D3D11 calls.
    UINT flags = D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    wchar_t debugLayer[2]{};
    if (GetEnvironmentVariableW(L"HEISENBERG_D3D11_DEBUG", debugLayer, ARRAYSIZE(debugLayer)) > 0 &&
        debugLayer[0] == L'1') {
        flags |= D3D11_CREATE_DEVICE_DEBUG;
    }
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_12_1,
        D3D_FEATURE_LEVEL_12_0,
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
    };
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory1* factory = nullptr;
    if (impl_->target) {
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
            return;
        }
        LUID targetLuid{};
        std::memcpy(&targetLuid, &*impl_->target, sizeof(targetLuid));
        for (UINT index = 0;; ++index) {
            IDXGIAdapter1* candidate = nullptr;
            if (factory->EnumAdapters1(index, &candidate) != S_OK) {
                break;
            }
            if (!candidate) {
                continue;
            }
            DXGI_ADAPTER_DESC1 desc{};
            const bool matches = SUCCEEDED(candidate->GetDesc1(&desc)) &&
                                 desc.AdapterLuid.LowPart == targetLuid.LowPart &&
                                 desc.AdapterLuid.HighPart == targetLuid.HighPart;
            if (matches) {
                adapter = candidate;
                break;
            }
            candidate->Release();
        }
        factory->Release();
        if (!adapter) {
            return;
        }
    }
    D3D_FEATURE_LEVEL selected{};
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    const HRESULT result = D3D11CreateDevice(
        adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
        ARRAYSIZE(levels), D3D11_SDK_VERSION, &device, &selected, &context
    );
    if (adapter) {
        adapter->Release();
    }
    if (FAILED(result) || !device || !context) {
        if (context) {
            context->Release();
        }
        if (device) {
            device->Release();
        }
        LOG_ERROR("D3D11Context: D3D11CreateDevice failed: 0x{:08x}", static_cast<unsigned>(result));
        return;
    }
    impl_->device = device;
    impl_->context = context;
    impl_->created = false;

    // FFmpeg's D3D11VA decoder runs on the decode thread while libplacebo
    // performs the color conversion on the presentation thread. Protect the
    // shared immediate context so both users can safely issue commands.
    ID3D10Multithread* multithread = nullptr;
    if (SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&multithread)))) {
        multithread->SetMultithreadProtected(TRUE);
        bool protectedAccess = multithread->GetMultithreadProtected();
        multithread->Release();
        if (!protectedAccess) {
            impl_->release();
            return;
        }
    } else {
        impl_->release();
        return;
    }

    ID3D11Device5* device5 = nullptr;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&device5)))) {
        D3D11_FEATURE_DATA_D3D11_OPTIONS5 options{};
        if (SUCCEEDED(
                device5->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS5, &options, sizeof(options))
            )) {
            impl_->tier2 = options.SharedResourceTier >= D3D11_SHARED_RESOURCE_TIER_2;
        }
        device5->Release();
    }

    IDXGIDevice* dxgiDevice = nullptr;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgiDevice)))) {
        IDXGIAdapter* adapter = nullptr;
        if (SUCCEEDED(dxgiDevice->GetAdapter(&adapter))) {
            DXGI_ADAPTER_DESC desc{};
            const bool described = SUCCEEDED(adapter->GetDesc(&desc));
            if (described) {
                std::memcpy(&impl_->adapter, &desc.AdapterLuid, sizeof(impl_->adapter));
            }
            impl_->created = described && (!impl_->target || *impl_->target == impl_->adapter);
            adapter->Release();
        }
        dxgiDevice->Release();
    }

    if (!impl_->created) {
        impl_->release();
        return;
    }
    LOG_INFO(
        "D3D11Context: device created, feature level 0x{:04x}, "
        "sharedResourceTier2={}",
        static_cast<unsigned>(selected), impl_->tier2
    );
}

int32_t D3D11Context::removedReason() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->device ? impl_->device->GetDeviceRemovedReason() : DXGI_ERROR_DEVICE_REMOVED;
}

D3D11Context::Identity D3D11Context::identity() const {
    std::lock_guard lock(impl_->mutex);
    return {
        impl_->generation, impl_->adapter, impl_->device && SUCCEEDED(impl_->device->GetDeviceRemovedReason())
    };
}

std::shared_ptr<ID3D11Device> D3D11Context::acquireDevice() const {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->device || FAILED(impl_->device->GetDeviceRemovedReason())) {
        return {};
    }
    impl_->device->AddRef();
    return {impl_->device, [](ID3D11Device* p) { p->Release(); }};
}

ID3D11Device* D3D11Context::device() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->device;
}

ID3D11DeviceContext* D3D11Context::context() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->context;
}

bool D3D11Context::sharedResourceTier2() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->tier2;
}

} // namespace heisenberg::renderer
