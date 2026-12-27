#include <Utiles/Performance/IPerformance.hpp>

#include "DeviceManager.hpp"

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace heisenberg::resource {
struct DeviceManager::State {
    std::mutex mutex;
    std::condition_variable_any changed;
    Devices devices;
    Factory factory;
    bool closed{};
    uint64_t sequence{};
    std::map<std::pair<DeviceId, Api>, std::shared_ptr<Generation>> current;
    std::map<DeviceKey, std::weak_ptr<Generation>> history;
};

DeviceManager::DeviceManager(Factory f) : state_(std::make_shared<State>()) {
    state_->factory = std::move(f);
}

Devices DeviceManager::devices() const {
    std::lock_guard lock(state_->mutex);
    return state_->devices;
}

void DeviceManager::publish(std::vector<DeviceInfo> items) {
    std::vector<std::shared_ptr<Generation>> retired;
    auto& s = *state_;
    std::lock_guard lock(s.mutex);
    if (s.closed) {
        return;
    }
    for (auto& [key, g] : s.current) {
        if (!g) {
            continue;
        }
        auto old = std::ranges::find(s.devices.items, key.first, &DeviceInfo::id);
        if (old == s.devices.items.end() || std::ranges::find(items, *old) == items.end()) {
            g->active = false;
            retired.push_back(std::move(g));
        }
    }
    s.devices = {s.devices.version + 1, std::move(items)};
    s.changed.notify_all();
}

Result<DeviceLease> DeviceManager::acquire(DeviceId id, Api api, const Request& request) {
    PERF_SCOPE("Resource.AcquireDevice");
    auto state = state_;
    auto& s = *state;
    DeviceLease lease;
    std::shared_ptr<Generation> g;
    std::unique_lock lock(s.mutex);
    auto status = [&] {
        if (s.closed) {
            return Error::Closed;
        }
        if (request.stop.stop_requested()) {
            return Error::Cancelled;
        }
        if (request.deadline != Deadline{} && Clock::now() >= request.deadline) {
            return Error::Timeout;
        }
        return Error::None;
    };
    if (auto e = status(); e != Error::None) {
        return {{}, e};
    }
    auto i = std::ranges::find(s.devices.items, id, &DeviceInfo::id);
    if (i == s.devices.items.end()) {
        return {{}, Error::DeviceMissing};
    }
    if (std::ranges::count(s.devices.items, id, &DeviceInfo::id) > 1) {
        return {{}, Error::DeviceAmbiguous};
    }
    if (i->software || !(api == Api::Vulkan ? i->vulkan : i->d3d)) {
        return {{}, Error::Unsupported};
    }
    auto& slot = s.current[{id, api}];
    if (!slot) {
        auto info = *i;
        g = std::make_shared<Generation>();
        g->key = {id, api, ++s.sequence};
        std::erase_if(s.history, [](auto& item) { return item.second.expired(); });
        s.history[g->key] = g;
        slot = g;
        lock.unlock();
        Native native;
        std::string message;
        try {
            native = s.factory(info, g->key);
        } catch (const std::exception& e) {
            message = e.what();
        } catch (...) {
            message = "Device factory failed";
        }
        lock.lock();
        if (!g->active || s.closed) {
            lock.unlock();
            return {{}, Error::DeviceLost};
        }
        if (!native) {
            g->failure = Error::CreationFailed;
            g->detail = message;
            g->active = false;
            slot.reset();
            s.changed.notify_all();
            return {{}, Error::CreationFailed, std::move(message)};
        }
        g->native = std::move(native);
        s.changed.notify_all();
    } else {
        g = slot;
        if (!g->native) {
            if (request.deadline == Deadline{}) {
                return {{}, Error::WouldBlock};
            }
            s.changed.wait_until(lock, request.stop, request.deadline, [&] {
                return !g->active || g->native || s.closed;
            });
        }
    }
    if (auto e = status(); e != Error::None) {
        return {{}, e};
    }
    if (!g->active) {
        return {{}, g->failure, g->detail};
    }
    lease.owner_ = std::move(g);
    return {std::move(lease)};
}

bool DeviceManager::invalidate(DeviceKey key) {
    std::shared_ptr<Generation> retired;
    std::lock_guard lock(state_->mutex);
    auto i = state_->current.find({key.id, key.api});
    if (i == state_->current.end() || !i->second || i->second->key != key) {
        return false;
    }
    retired = std::move(i->second);
    retired->active = false;
    state_->changed.notify_all();
    return true;
}

std::map<DeviceKey, size_t> DeviceManager::shutdown(Deadline deadline) {
    auto& s = *state_;
    std::unique_lock lock(s.mutex);
    s.closed = true;
    std::vector<std::shared_ptr<Generation>> retired;
    for (auto& [key, g] : s.current) {
        if (g) {
            g->active = false;
            retired.push_back(std::move(g));
        }
    }
    s.changed.notify_all();
    lock.unlock();
    retired.clear();
    lock.lock();
    for (;;) {
        std::map<DeviceKey, size_t> report;
        for (auto& [k, g] : s.history) {
            if (auto n = g.use_count()) {
                report[k] = n;
            }
        }
        if (report.empty() || Clock::now() >= deadline) {
            return report;
        }
        lock.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        lock.lock();
    }
}
} // namespace heisenberg::resource
