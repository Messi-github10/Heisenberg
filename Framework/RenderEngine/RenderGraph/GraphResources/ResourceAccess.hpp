#pragma once

#include "GraphResourceDesc.hpp"

#include <Resources/Interface/Synchronization.hpp>

#include <algorithm>
#include <stdexcept>

namespace heisenberg::RenderGraph {

// Half-open byte intervals for buffers, mip intervals for images.
struct Range {
    uint64_t offset = 0, count = UINT64_MAX;
    auto operator<=>(const Range&) const = default;

    uint64_t end() const {
        return offset + count;
    }

    Range normalized(uint64_t length) const {
        if (offset >= length || !count || (count != UINT64_MAX && count > length - offset)) {
            throw std::out_of_range("Access outside resource range");
        }
        return {offset, count == UINT64_MAX ? length - offset : count};
    }

    bool contains(Range r) const {
        return offset <= r.offset && end() >= r.end();
    }

    bool overlaps(Range r) const {
        return offset < r.end() && r.offset < end();
    }
};

inline bool writes(hw::Access a) {
    return a == hw::Access::ComputeWrite || a == hw::Access::ComputeReadWrite ||
           a == hw::Access::TransferWrite;
}

inline bool reads(hw::Access a) {
    return !writes(a) || a == hw::Access::ComputeReadWrite;
}

struct ResourceAccess {
    NodeId node;
    hw::Access state;
    Range range;
    hw::Usage usage;
};

} // namespace heisenberg::RenderGraph
