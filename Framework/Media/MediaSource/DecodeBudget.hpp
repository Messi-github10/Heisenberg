#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <utility>

namespace heisenberg::media_source {

// Shared across all executors. No capacity waiter can hold a session while
// another executor is waiting for that same session to release resources.
enum class Resource { Sessions, Inputs, VideoBytes, AudioBytes, HardwareSessions, Count };

template <Resource Kind> class Reservation {
    static constexpr std::array<size_t, static_cast<size_t>(Resource::Count)> limits{
        32, 64, 512ull << 20, 256ull << 20, 8
    };
    inline static std::atomic_size_t used_{0};
    size_t charge_ = 0;

  public:
    static constexpr size_t limit = limits[static_cast<size_t>(Kind)];

    static size_t used() {
        return used_.load();
    }

    size_t size() const {
        return charge_;
    }

    Reservation() = default;
    Reservation(const Reservation&) = delete;
    Reservation& operator=(const Reservation&) = delete;

    Reservation(Reservation&& other) noexcept : charge_(std::exchange(other.charge_, 0)) {}

    Reservation& operator=(Reservation&& other) noexcept {
        if (&other != this) {
            clear();
            charge_ = std::exchange(other.charge_, 0);
        }
        return *this;
    }

    ~Reservation() {
        clear();
    }

    bool grow(size_t amount) {
        auto current = used_.load();
        do {
            if (amount > limit - current) {
                return false;
            }
        } while (!used_.compare_exchange_weak(current, current + amount));
        charge_ += amount;
        return true;
    }

    void release(size_t amount) {
        charge_ -= amount;
        used_.fetch_sub(amount);
    }

    void clear() {
        if (charge_) {
            release(charge_);
        }
    }
};

} // namespace heisenberg::media_source
