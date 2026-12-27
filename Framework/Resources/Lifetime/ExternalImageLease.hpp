#pragma once

#include <cstdint>
#include <mutex>
#include <compare>

namespace heisenberg::resource::gpu {

struct LoanId {
    uint64_t provider, slot, generation;
    auto operator<=>(const LoanId&) const = default;
};

class ExternalImageLease {
  public:
    ExternalImageLease(LoanId id, uint64_t ready);
    bool claim(LoanId id);
    void submitted(uint64_t point);
    bool release(LoanId id, uint64_t completed);

    LoanId id() const {
        return id_;
    }

    uint64_t ready() const {
        return ready_;
    }

  private:
    const LoanId id_;
    const uint64_t ready_;
    std::mutex mutex_;
    bool claimed_ = false, returned_ = false;
    uint64_t point_ = 0;
};

} // namespace heisenberg::resource::gpu
