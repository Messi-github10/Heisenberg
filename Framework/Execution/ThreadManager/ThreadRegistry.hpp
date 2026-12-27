#pragma once

#include <Execution/DedicatedThread/DedicatedThread.hpp>

#include <compare>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace heisenberg {

enum class ThreadRole { Decode, Render, Driver, Export, ResourceMonitor };

struct ThreadKey {
    ThreadRole role;
    std::uint64_t instance;
    auto operator<=>(const ThreadKey&) const = default;
};

struct ThreadSnapshot {
    ThreadKey key;
    std::string name;
    ThreadStatus status;
};

class ThreadRegistry {
    friend class ThreadManager;
    DedicatedThread& start(ThreadKey key, std::string name, ThreadEntry entry);
    ThreadStatus stop(ThreadKey key);
    std::vector<ThreadSnapshot> snapshot() const;
    void stopGroup(bool drivers, std::vector<ThreadSnapshot>& failures);

    ThreadSnapshot remove(ThreadKey key);

    struct Record {
        std::string name;
        std::unique_ptr<DedicatedThread> thread;
    };

    mutable std::mutex mutex_;
    std::map<ThreadKey, Record> records_;
};

} // namespace heisenberg
