#include "ThreadRegistry.hpp"

#include <stdexcept>

namespace heisenberg {

DedicatedThread& ThreadRegistry::start(ThreadKey key, std::string name, ThreadEntry entry) {
    auto thread = std::make_unique<DedicatedThread>(std::move(entry));
    std::lock_guard lock(mutex_);
    auto [it, inserted] = records_.try_emplace(key, std::move(name), std::move(thread));
    if (!inserted) {
        throw std::logic_error("Thread role already registered for instance");
    }
    try {
        it->second.thread->start();
    } catch (...) {
        records_.erase(it);
        throw;
    }
    return *it->second.thread;
}

ThreadStatus ThreadRegistry::stop(ThreadKey key) {
    DedicatedThread* thread;
    {
        std::lock_guard lock(mutex_);
        thread = records_.at(key).thread.get();
    }
    thread->requestStop();
    thread->join();
    return remove(key).status;
}

ThreadSnapshot ThreadRegistry::remove(ThreadKey key) {
    // Destroy captured business objects outside the registry lock.
    std::map<ThreadKey, Record>::node_type retired;
    {
        std::lock_guard lock(mutex_);
        retired = records_.extract(key);
    }
    auto& record = retired.mapped();
    return {key, std::move(record.name), record.thread->status()};
}

std::vector<ThreadSnapshot> ThreadRegistry::snapshot() const {
    std::lock_guard lock(mutex_);
    std::vector<ThreadSnapshot> result;
    for (const auto& [key, record] : records_) {
        result.push_back({key, record.name, record.thread->status()});
    }
    return result;
}

void ThreadRegistry::stopGroup(bool drivers, std::vector<ThreadSnapshot>& failures) {
    // Only the manager owner mutates records. Signal all peers before joining.
    std::vector<std::pair<ThreadKey, DedicatedThread*>> group;
    {
        std::lock_guard lock(mutex_);
        for (auto& [key, record] : records_) {
            if ((key.role == ThreadRole::Driver) == drivers) {
                group.emplace_back(key, record.thread.get());
            }
        }
    }
    for (auto [key, thread] : group) {
        thread->requestStop();
    }
    for (auto [key, thread] : group) {
        thread->join();
    }
    for (auto [key, thread] : group) {
        auto retired = remove(key);
        if (retired.status.error) {
            failures.push_back(std::move(retired));
        }
    }
}

} // namespace heisenberg
