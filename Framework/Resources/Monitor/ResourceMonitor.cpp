#include "ResourceMonitor.hpp"

#include <windows.h>
#include <psapi.h>

#include <algorithm>

namespace heisenberg::resource {
Subscription ResourceMonitor::subscribe(Listener listener) {
    auto item = std::make_shared<const Listener>(std::move(listener));
    std::lock_guard lock(mutex_);
    listeners_.push_back(item);
    return item;
}

void ResourceMonitor::notify(Event e) {
    std::vector<std::weak_ptr<const Listener>> copy;
    {
        std::lock_guard lock(mutex_);
        std::erase_if(listeners_, [](auto& w) { return w.expired(); });
        copy = listeners_;
    }
    for (auto& w : copy) {
        if (auto listener = w.lock()) {
            try {
                (*listener)(e);
            } catch (...) { /* isolate subscriber failures */
            }
        }
    }
}

void ResourceMonitor::refresh(ResourceBudget& ledger, const IDeviceProvider* provider) {
    std::unique_lock lock(mutex_);
    if (busy_) {
        again_ = true;
        return;
    }
    busy_ = true;
    auto previous = last_.accounts;
    do {
        again_ = false;
        Snapshot sample;
        sample.sequence = last_.sequence + 1;
        lock.unlock();
        sample.sampled = Clock::now();
        if (provider) {
            sample.memory = provider->memory(ledger);
        }
        for (auto& o : sample.memory) {
            ledger.sample(o.domain, sample.sequence, o.boundary, o.budget, o.usage);
        }
        // Missing observations must not leave a stale DXGI floor forever.
        for (auto& [domain, account] : ledger.snapshot()) {
            if (!account.usage) {
                continue;
            }
            if (std::ranges::find(sample.memory, domain, &Observation::domain) == sample.memory.end()) {
                ledger.sample(domain, sample.sequence, ledger.boundary(domain), {}, {});
            }
        }
        sample.accounts = ledger.snapshot();
        PROCESS_MEMORY_COUNTERS_EX p{};
        if (GetProcessMemoryInfo(
                GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&p), sizeof(p)
            )) {
            sample.workingSet = p.WorkingSetSize;
            sample.privateBytes = p.PrivateUsage;
        }
        MEMORYSTATUSEX ram{sizeof(ram)};
        if (GlobalMemoryStatusEx(&ram)) {
            sample.availableRam = ram.ullAvailPhys;
        }
        lock.lock();
        last_ = std::move(sample);
    } while (again_);
    busy_ = false;
    auto current = last_.accounts;
    auto sequence = last_.sequence;
    lock.unlock();
    for (auto& [domain, account] : current) {
        if (previous[domain].pressure != account.pressure) {
            notify({Event::Type::PressureChanged, {}, 0, {}, domain, account.pressure, sequence});
        }
    }
    notify({Event::Type::Memory, {}, 0, {}, {}, {}, sequence});
}

Snapshot ResourceMonitor::snapshot() {
    std::lock_guard lock(mutex_);
    return last_;
}
} // namespace heisenberg::resource
