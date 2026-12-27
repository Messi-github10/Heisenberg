#pragma once

#include "DeviceSelector.hpp"

#include <atomic>
#include <typeindex>
#include <functional>
#include <map>

namespace heisenberg::resource {
class Native {
    std::shared_ptr<void> pointer_;
    std::type_index type_{typeid(void)};

  public:
    Native() = default;

    template <class T> Native(std::shared_ptr<T> p) : pointer_(std::move(p)), type_(typeid(T)) {}

    explicit operator bool() const {
        return bool(pointer_);
    }

    template <class T> T* get() const {
        return type_ == typeid(T) ? static_cast<T*>(pointer_.get()) : nullptr;
    }
};

struct Generation {
    DeviceKey key;
    std::atomic<bool> active{true};
    Native native;
    Error failure = Error::DeviceLost;
    std::string detail;
};

class DeviceLease {
    friend class DeviceManager;
    std::shared_ptr<Generation> owner_;

  public:
    DeviceKey key() const {
        return owner_ ? owner_->key : DeviceKey{};
    }

    explicit operator bool() const {
        return owner_ && owner_->active;
    }

    template <class T> std::shared_ptr<T> context() const {
        if (!*this) {
            return {};
        }
        auto* ptr = owner_->native.get<T>();
        return ptr ? std::shared_ptr<T>(owner_, ptr) : nullptr;
    }
};

using Factory = std::function<Native(const DeviceInfo&, DeviceKey)>;

class DeviceManager {
    struct State;
    std::shared_ptr<State> state_;

  public:
    explicit DeviceManager(Factory);
    Devices devices() const;
    void publish(std::vector<DeviceInfo>);
    Result<DeviceLease> acquire(DeviceId, Api, const Request& = {});
    bool invalidate(DeviceKey);
    std::map<DeviceKey, size_t> shutdown(Deadline);
};
} // namespace heisenberg::resource
