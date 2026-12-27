#pragma once

#include "BudgetPolicy.hpp"

#include <Resources/ResourceTypes.hpp>

#include <map>

namespace heisenberg::resource {
enum class Kind { Cpu, Local, NonLocal, DecodeSlots, RenderSlots, EncodeSlots };

struct Domain {
    Kind kind{};
    DeviceId adapter{};
    uint32_t node{};
    auto operator<=>(const Domain&) const = default;
};

using Batch = std::map<Domain, uint64_t>;
using Pressure = gpu::Pressure;

struct Account {
    uint64_t cap = UINT64_MAX, margin{}, pending{}, tracked{}, peak{}, growth{}, sequence{};
    std::optional<uint64_t> budget, usage;
    Pressure pressure{};
    uint64_t headroom() const;
    uint64_t floor() const;
    uint64_t limit() const;
};
struct Ledger;
struct Charge;
using Allocation = std::shared_ptr<const Charge>;

struct Charge {
    const uint64_t id;
    const Domain domain;
    const uint64_t bytes;
    const std::string task;

  private:
    friend class Reservation;
    std::shared_ptr<Ledger> owner;
    Charge(uint64_t, Domain, uint64_t, std::string);

  public:
    Charge(const Charge&) = delete;
    Charge& operator=(const Charge&) = delete;
    ~Charge();
};

class Reservation {
    friend class ResourceBudget;
    std::shared_ptr<Ledger> owner_;
    Batch pending_;
    std::string task_;

  public:
    Reservation() = default;
    Reservation(const Reservation&) = delete;
    Reservation(Reservation&&) noexcept = default;
    Reservation& operator=(Reservation&&) noexcept;
    Allocation commit(Domain, uint64_t);
    void cancel();

    ~Reservation() {
        cancel();
    }
};

class ResourceBudget {
    std::shared_ptr<Ledger> ledger_;

  public:
    ResourceBudget();
    void configure(Domain, uint64_t cap, uint64_t margin = 0);
    Result<Reservation> reserve(Batch, const Request& = {});
    std::map<Domain, Account> snapshot() const;
    uint64_t boundary(Domain) const;
    void sample(
        Domain,
        uint64_t sequence,
        uint64_t boundary,
        std::optional<uint64_t> budget,
        std::optional<uint64_t> usage
    );
    void close();
};
} // namespace heisenberg::resource
