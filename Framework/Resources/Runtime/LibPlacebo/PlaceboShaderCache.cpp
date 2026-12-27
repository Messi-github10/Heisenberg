#include "PlaceboShaderCache.hpp"
#include "PlaceboGpuContext.hpp"

#include <Utiles/Logger/Logger.hpp>
#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <span>
#include <vector>

namespace heisenberg::renderer {
namespace {
namespace fs = std::filesystem;
constexpr size_t maxBytes = 32u << 20;
constexpr size_t maxFileBytes = maxBytes + (4u << 20); // serialized entry headers and padding

// Check the entire snapshot before handing sizes from disk to API 365's loader.
uint64_t checksum(std::span<const uint8_t> bytes) {
    uint64_t value = 14695981039346656037ull;
    for (auto b : bytes) {
        value = (value ^ b) * 1099511628211ull;
    }
    return value;
}

std::wstring environment(const wchar_t* key) {
    const auto length = GetEnvironmentVariableW(key, nullptr, 0);
    if (!length) {
        return {};
    }
    std::wstring value(length, L'\0');
    const auto n = GetEnvironmentVariableW(key, value.data(), length);
    if (!n || n >= length) {
        return {};
    }
    value.resize(n);
    return value;
}

fs::path cacheRoot() {
    const auto overrideDir = environment(L"HEISENBERG_LIBPLACEBO_CACHE_DIR");
    if (!overrideDir.empty()) {
        return overrideDir == L"off" ? fs::path{} : fs::path(overrideDir);
    }
    auto local = environment(L"LOCALAPPDATA");
    if (local.empty()) {
        return {};
    }
    return fs::path(local) / "Heisenberg" / "Cache" / "libplacebo";
}

std::shared_ptr<PlaceboShaderCache> acquire(const std::string& deviceKey) {
    const auto root = cacheRoot();
    if (root.empty() || deviceKey.empty()) {
        return std::make_shared<PlaceboShaderCache>(fs::path{});
    }
    const auto path =
        root / std::format("v1-{}.{}.{}-{}.bin", PL_MAJOR_VER, PL_API_VER, PL_FIX_VER, deviceKey);
    static std::mutex mutex;
    static std::map<fs::path, std::weak_ptr<PlaceboShaderCache>> caches;
    std::lock_guard lock(mutex);
    std::erase_if(caches, [](const auto& item) { return item.second.expired(); });
    auto& entry = caches[path];
    if (auto active = entry.lock()) {
        return active;
    }
    auto created = std::make_shared<PlaceboShaderCache>(path);
    entry = created;
    return created;
}

std::string hexId(const uint8_t (&id)[VK_UUID_SIZE]) {
    std::string result;
    for (auto b : id) {
        result += std::format("{:02x}", b);
    }
    return result;
}

std::string d3dKey(ID3D11Device* device) {
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (!device || FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) ||
        FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&desc))) {
        return {};
    }
    LARGE_INTEGER version{};
    // If the driver does not expose a version, scope bytecode to the active adapter LUID.
    if (FAILED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version))) {
        version.HighPart = desc.AdapterLuid.HighPart;
        version.LowPart = desc.AdapterLuid.LowPart;
    }
    return std::format(
        "d3d11-{:x}-{:x}-{:x}-{:x}-{:x}", desc.VendorId, desc.DeviceId, desc.SubSysId,
        static_cast<unsigned>(device->GetFeatureLevel()), version.QuadPart
    );
}
} // namespace

std::shared_ptr<PlaceboShaderCache> PlaceboShaderCache::forVulkan(const VulkanResources& vk) noexcept {
    try {
        auto query = vk.getProcAddr ? reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
                                          vk.getProcAddr(vk.instance, "vkGetPhysicalDeviceProperties2")
                                      )
                                    : nullptr;
        if (!query || !vk.physDevice) {
            return acquire({});
        }
        VkPhysicalDeviceIDProperties ids{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &ids};
        query(vk.physDevice, &info);
        const auto& p = info.properties;
        return acquire(
            std::format(
                "vulkan-{:x}-{:x}-{:x}-{}-{}", p.vendorID, p.deviceID, p.driverVersion, hexId(ids.deviceUUID),
                hexId(p.pipelineCacheUUID)
            )
        );
    } catch (...) {
        return {};
    }
}

std::shared_ptr<PlaceboShaderCache> PlaceboShaderCache::forD3D11(ID3D11Device* device) noexcept {
    try {
        return acquire(d3dKey(device));
    } catch (...) {
        return {};
    }
}

PlaceboShaderCache::PlaceboShaderCache(fs::path file) : file_(std::move(file)) {
    auto params = pl_cache_default_params;
    params.max_total_size = maxBytes;
    params.max_object_size = 8u << 20;
    // The cache can be shared by GPUs with different log lifetimes.
    cache_ = pl_cache_create(&params);
    if (!file_.empty()) {
        try {
            load();
        } catch (...) {
            pl_cache_reset(cache_);
            loaded_ = 0;
        }
    }
    signature_ = pl_cache_signature(cache_);
}

PlaceboShaderCache::~PlaceboShaderCache() {
    try {
        if (!file_.empty() && pl_cache_objects(cache_) > 0 &&
            (pl_cache_objects(cache_) != loaded_ || pl_cache_signature(cache_) != signature_)) {
            save();
        }
    } catch (...) {
        // A failed cache write must not interrupt device shutdown.
    }
    pl_cache_destroy(&cache_);
}

void PlaceboShaderCache::load() {
    std::ifstream stream(file_, std::ios::binary | std::ios::ate);
    if (!stream) {
        return;
    }
    const std::streamoff size = stream.tellg();
    std::array<uint64_t, 2> header{};
    if (size <= static_cast<std::streamoff>(sizeof(header)) || size > maxFileBytes) {
        return;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(size) - sizeof(header));
    stream.seekg(0);
    if (!stream.read(reinterpret_cast<char*>(header.data()), sizeof(header)) ||
        !stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size()) || !header[0] ||
        header[0] > bytes.size() || header[1] != checksum(bytes)) {
        LOG_WARN("Ignoring damaged libplacebo shader cache");
        return;
    }
    const int count = pl_cache_load(cache_, bytes.data(), bytes.size());
    if (count < 1 || static_cast<uint64_t>(count) != header[0]) {
        pl_cache_reset(cache_);
        return;
    }
    loaded_ = count;
    LOG_DEBUG("Loaded {} libplacebo cache objects ({} bytes)", loaded_, bytes.size());
}

void PlaceboShaderCache::save() const {
    const auto size = pl_cache_save(cache_, nullptr, 0);
    std::array<uint64_t, 2> header{};
    if (!size || size > maxFileBytes - sizeof(header)) {
        return;
    }
    std::vector<uint8_t> bytes(size);
    if (pl_cache_save(cache_, bytes.data(), size) != size) {
        return;
    }
    header = {static_cast<uint64_t>(pl_cache_objects(cache_)), checksum(bytes)};

    std::error_code ec;
    fs::create_directories(file_.parent_path(), ec);
    if (ec) {
        LOG_WARN("Cannot create libplacebo cache directory ({})", ec.value());
        return;
    }
    static std::atomic_uint64_t sequence{};
    auto tmp = file_;
    tmp += std::format(".{}.{}.tmp", GetCurrentProcessId(), ++sequence);
    std::ofstream stream(tmp, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(header.data()), sizeof(header));
    stream.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    stream.close();
    if (!stream || !MoveFileExW(tmp.c_str(), file_.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        fs::remove(tmp, ec);
        LOG_WARN("Could not publish libplacebo shader cache");
        return;
    }
    LOG_DEBUG("Saved {} libplacebo cache objects ({} bytes)", header[0], bytes.size());
}
} // namespace heisenberg::renderer
