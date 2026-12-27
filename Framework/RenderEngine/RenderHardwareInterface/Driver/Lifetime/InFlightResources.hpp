#pragma once

#include <Resources/Lifetime/ResourcePointer.hpp>

#include <map>
#include <vector>

namespace heisenberg::RenderHardwareInterface {

class InFlightResources {
  public:
    using Batch = std::vector<resource::gpu::ResourcePointer<void>>;
    void submit(uint64_t point, Batch resources);
    void collect(uint64_t completed);

    size_t pending() const {
        return batches_.size();
    }

  private:
    std::map<uint64_t, Batch> batches_;
};

} // namespace heisenberg::RenderHardwareInterface
