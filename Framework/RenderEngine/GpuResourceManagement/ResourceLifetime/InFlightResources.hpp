#pragma once
#include "ResourcePointer.hpp"
#include <map>
#include <vector>

namespace heisenberg::GpuResourceManagement {

class InFlightResources {
public:
    using Batch = std::vector<ResourcePointer<void>>;
    void submit(uint64_t point, Batch resources);
    void collect(uint64_t completed);
    size_t pending() const { return batches_.size(); }
private:
    std::map<uint64_t, Batch> batches_;
};

} // namespace heisenberg::GpuResourceManagement
