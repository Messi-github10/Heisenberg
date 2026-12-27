#pragma once

#include <memory>
#include <stdexcept>
#include <vector>

namespace heisenberg::resource::gpu {
// One recording thread. Tickets and mapped CPU views pin a slot until both
// are released. The backend owns the fence and validates device identity.
template <class Slot> class ReadbackPool {
    size_t limit_;
    std::vector<std::shared_ptr<Slot>> slots_;

  public:
    explicit ReadbackPool(size_t limit) : limit_(limit) {}

    ReadbackPool(const ReadbackPool&) = delete;

    template <class Initialize> std::shared_ptr<Slot> borrow(Initialize initialize) {
        for (const auto& slot : slots_) {
            if (slot.use_count() == 1) {
                return slot;
            }
        }
        if (slots_.size() >= limit_) {
            throw std::runtime_error("No available readback slot");
        }
        auto slot = std::make_shared<Slot>();
        initialize(*slot);
        slots_.push_back(slot);
        return slot;
    }
};
} // namespace heisenberg::resource::gpu
