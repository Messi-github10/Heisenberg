#include "DeferredDeletionQueue.hpp"

#include <stdexcept>

namespace heisenberg::resource::gpu {

void DeferredDeletionQueue::defer(
    uint64_t point,
    std::function<bool()> ready,
    std::function<void()> destroy
) {
    if (!ready || !destroy) {
        throw std::invalid_argument("Missing deletion condition or callback");
    }
    items_.push_back({point, std::move(ready), std::move(destroy)});
}

void DeferredDeletionQueue::collect(uint64_t completed) {
    // A child destructor can unblock its parent earlier in the list.
    bool progress;
    do {
        progress = false;
        for (size_t i = 0; i < items_.size();) {
            auto& item = items_[i];
            if (item.point > completed || !item.ready()) {
                ++i;
                continue;
            }
            auto destroy = std::move(item.destroy);
            if (i + 1 != items_.size()) {
                item = std::move(items_.back());
            }
            items_.pop_back();
            destroy();
            progress = true;
        }
    } while (progress && !items_.empty());
}

} // namespace heisenberg::resource::gpu
