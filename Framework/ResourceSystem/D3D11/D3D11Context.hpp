#pragma once

#include <Common/NonCopy.hpp>

#include <memory>
#include <mutex>
#include <optional>
#include <cstdint>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace heisenberg::renderer {

class D3D11Context final : public NonCopy {
  public:
    static D3D11Context& instance();
    explicit D3D11Context(std::optional<uint64_t> adapter = {}, uint64_t generation = 1);
    static std::recursive_mutex& access(ID3D11Device*);
    ~D3D11Context();

    struct Identity {
        uint64_t generation = 0, adapter = 0;
        bool valid = false;
    };
    // Replacement is for a coordinated restart. Existing device owners
    // must retain their COM references while finishing outstanding work.
    void createDevice(bool replace = false);
    Identity identity() const;
    int32_t removedReason() const;
    // Pin the device while opening an FFmpeg hardware context.
    std::shared_ptr<ID3D11Device> acquireDevice() const;
    ID3D11Device* device() const;
    ID3D11DeviceContext* context() const;
    bool sharedResourceTier2() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace heisenberg::renderer
