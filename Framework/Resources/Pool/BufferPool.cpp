#include "BufferPool.hpp"

#include <bit>
#include <stdexcept>

namespace heisenberg::resource::gpu {

uint64_t BufferPool::bytes(const Descriptor& d) {
    if (!d.size || !std::has_single_bit(d.alignment) || !uint32_t(d.usage) ||
        hw::has(d.usage, hw::Usage::Sampled)) {
        throw std::invalid_argument("Invalid pooled buffer");
    }
    return d.size;
}

bool BufferPool::compatible(const Descriptor& a, const Descriptor& b) {
    return a.size >= b.size && hw::has(a.usage, b.usage) && a.alignment >= b.alignment && a.host == b.host &&
           a.dedicated == b.dedicated;
}

} // namespace heisenberg::resource::gpu
