#pragma once

#include "RenderSnapshot.hpp"

namespace heisenberg::MultithreadedRendering {

struct SnapshotResult {
    Snapshot snapshot;
    std::vector<std::string> diagnostics;

    explicit operator bool() const {
        return bool(snapshot);
    }
};

struct RenderSnapshotBuilder {
    static SnapshotResult build(const renderer::RenderRequest&, uint64_t requestId, uint64_t generation);
};

} // namespace heisenberg::MultithreadedRendering
