#pragma once
#include <deque>
#include <memory>
#include <cstdint>

namespace heisenberg::RenderHardwareInterface {

class ResourceLifetime {
public:
    void retain(uint64_t point, std::shared_ptr<void> resource) {
        pending_.emplace_back(point, std::move(resource));
    }
    void collect(uint64_t completed) {
        while (!pending_.empty() && pending_.front().first <= completed) pending_.pop_front();
    }
private:
    std::deque<std::pair<uint64_t, std::shared_ptr<void>>> pending_;
};

} // namespace heisenberg::RenderHardwareInterface
