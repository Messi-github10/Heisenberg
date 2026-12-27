#pragma once

#include <cstdint>
#include <compare>
#include <functional>

namespace heisenberg::RenderHardwareInterface {

enum class Kind { Buffer, Texture, View, Sampler, Program, Pipeline };

struct ResourceId {
    uint64_t owner = 0;
    uint32_t slot = 0, generation = 0;
    Kind kind{};
    auto operator<=>(const ResourceId&) const = default;
};

template <Kind K> class Handle {
  public:
    Handle() = default;

    explicit operator bool() const {
        return id_.owner != 0;
    }

    ResourceId id() const {
        return id_;
    }

    auto operator<=>(const Handle&) const = default;

  private:
    friend class HandleAllocator;
    friend class Driver;

    explicit Handle(ResourceId id) : id_(id) {}

    ResourceId id_;
};
} // namespace heisenberg::RenderHardwareInterface

template <heisenberg::RenderHardwareInterface::Kind K>
struct std::hash<heisenberg::RenderHardwareInterface::Handle<K>> {
    size_t operator()(heisenberg::RenderHardwareInterface::Handle<K> h) const noexcept {
        auto id = h.id();
        return hash<uint64_t>{}((uint64_t(id.slot) << 32) | id.generation) ^ id.owner;
    }
};
