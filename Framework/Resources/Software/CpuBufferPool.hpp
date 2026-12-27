#pragma once

#include <Resources/Budget/ResourceBudget.hpp>

#include <span>

namespace heisenberg::resource {
struct CpuRequest {
    size_t bytes{}, alignment = 64, padding{};
    bool zero{}, direct{};
};

class CpuBuffer {
    friend class CpuBufferPool;
    std::shared_ptr<std::byte> data_;

  public:
    size_t size{}, capacity{}, alignment{};
    uint64_t id{};
    CpuBuffer() = default;
    CpuBuffer(CpuBuffer&&) = default;
    CpuBuffer& operator=(CpuBuffer&&) = default;
    std::span<std::byte> writable();
    std::shared_ptr<const std::byte> slice(size_t offset, size_t length) const;
};

class CpuBufferPool {
    struct State;
    std::shared_ptr<State> state_;

  public:
    CpuBufferPool(ResourceBudget, size_t cacheLimit, std::chrono::seconds ttl = std::chrono::seconds(30));
    Result<CpuBuffer> borrow(CpuRequest, const Request& = {});
    size_t trim(size_t keep = 0);
    size_t idleBytes() const;
    void close();
};
} // namespace heisenberg::resource
