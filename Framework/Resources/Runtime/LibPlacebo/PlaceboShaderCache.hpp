#pragma once

#include <filesystem>
#include <memory>

#include <libplacebo/cache.h>

struct ID3D11Device;

namespace heisenberg::renderer {
struct VulkanResources;

// The cache outlives the attached pl_gpu. libplacebo synchronizes concurrent
// cache access. Only the last session for a device writes its snapshot.
class PlaceboShaderCache final {
  public:
    static std::shared_ptr<PlaceboShaderCache> forVulkan(const VulkanResources&) noexcept;
    static std::shared_ptr<PlaceboShaderCache> forD3D11(ID3D11Device*) noexcept;

    explicit PlaceboShaderCache(std::filesystem::path file);
    ~PlaceboShaderCache();
    PlaceboShaderCache(const PlaceboShaderCache&) = delete;
    PlaceboShaderCache& operator=(const PlaceboShaderCache&) = delete;

    pl_cache get() const {
        return cache_;
    }

  private:
    void load();
    void save() const;
    std::filesystem::path file_;
    pl_cache cache_{};
    uint64_t signature_{};
    int loaded_{};
};

} // namespace heisenberg::renderer
