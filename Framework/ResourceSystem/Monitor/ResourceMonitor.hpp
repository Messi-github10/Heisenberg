#pragma once
#include "../DXGI/DXGIAdapterEnumerator.hpp"
#include <functional>
#include "../Vulkan/MemoryAllocator/AllocationStats.hpp"
#include <mutex>
namespace heisenberg::resource {
struct Event {
    enum class Type { Memory, Lost, Recovered, Failed, PressureChanged } type;
    DeviceKey key{};
    int64_t code{};
    std::string stage;
    Domain domain{};
    Pressure pressure{};
    uint64_t sequence{};
};
struct Snapshot {
    uint64_t sequence{};
    Deadline sampled{};
    std::vector<Observation> memory;
    DeviceKey vulkan, lastInput;
    Transfer lastTransfer{};
    std::optional<GpuResourceManagement::AllocationStats> heaps;
    std::map<Domain, Account> accounts;
    uint64_t idleCpu{}, workingSet{}, privateBytes{}, availableRam{};
};
using Listener = std::function<void(const Event&)>;
using Subscription = std::shared_ptr<const Listener>;
class ResourceMonitor {
    std::mutex mutex_;
    std::vector<std::weak_ptr<const Listener>> listeners_;
    Snapshot last_;
    bool busy_{}, again_{};

  public:
    Subscription subscribe(Listener);
    void notify(Event);
    void refresh(ResourceBudget&);
    Snapshot snapshot();
};
} // namespace heisenberg::resource
