#pragma once

#include <functional>
#include <vector>
#include <cstdint>

namespace heisenberg::resource::gpu {

class DeferredDeletionQueue {
  public:
    // Predicates include outstanding command, child and external references.
    void defer(uint64_t point, std::function<bool()> ready, std::function<void()> destroy);
    void collect(uint64_t completed);

    size_t pending() const {
        return items_.size();
    }

  private:
    struct Item {
        uint64_t point;
        std::function<bool()> ready;
        std::function<void()> destroy;
    };

    std::vector<Item> items_;
};

} // namespace heisenberg::resource::gpu
