#include "ExternalImageLease.hpp"

#include <stdexcept>

namespace heisenberg::resource::gpu {

ExternalImageLease::ExternalImageLease(LoanId id, uint64_t ready) : id_(id), ready_(ready) {}

bool ExternalImageLease::claim(LoanId id) {
    std::lock_guard lock(mutex_);
    if (id != id_ || claimed_ || returned_) {
        return false;
    }
    claimed_ = true;
    return true;
}

void ExternalImageLease::submitted(uint64_t point) {
    std::lock_guard lock(mutex_);
    if (!point || !claimed_ || returned_ || point_) {
        throw std::logic_error("Invalid image submission");
    }
    point_ = point;
}

bool ExternalImageLease::release(LoanId id, uint64_t completed) {
    std::lock_guard lock(mutex_);
    if (id != id_ || returned_ || completed < point_) {
        return false;
    }
    returned_ = true;
    return true;
}

} // namespace heisenberg::resource::gpu
