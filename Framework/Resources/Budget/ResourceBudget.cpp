#include <Utiles/Performance/IPerformance.hpp>

#include "ResourceBudget.hpp"

#include <algorithm>
#include <condition_variable>
#include <list>
#include <mutex>

namespace heisenberg::resource {
static uint64_t add(uint64_t x, uint64_t y) {
    return x + std::min(UINT64_MAX - x, y);
}

uint64_t Account::limit() const {
    return std::min(cap, budget.value_or(cap));
}

uint64_t Account::floor() const {
    return std::max(tracked, usage ? add(*usage, growth) : 0);
}

uint64_t Account::headroom() const {
    return limit() - std::min(limit(), add(margin, add(floor(), pending)));
}

static void update(Account& a) {
    a.peak = std::max(a.peak, a.tracked);
    a.pressure =
        gpu::BudgetPolicy{}.evaluate(a.pressure, add(a.floor(), a.pending), a.limit(), 0, 0).pressure;
}

struct Ledger {
    std::mutex mutex;
    std::condition_variable_any changed;
    bool closed{};
    uint64_t next{};
    std::map<Domain, Account> accounts;
    std::map<Domain, uint64_t> committed;
    std::list<const Batch*> waiters;
};

ResourceBudget::ResourceBudget() : ledger_(std::make_shared<Ledger>()) {}

void ResourceBudget::configure(Domain d, uint64_t cap, uint64_t margin) {
    std::lock_guard lock(ledger_->mutex);
    auto& a = ledger_->accounts[d];
    a.cap = cap;
    a.margin = margin;
    update(a);
    ledger_->changed.notify_all();
}

Result<Reservation> ResourceBudget::reserve(Batch batch, const Request& request) {
    PERF_SCOPE("Resource.BudgetWait");
    Reservation token;
    token.task_ = request.task;
    auto& l = *ledger_;
    std::unique_lock lock(l.mutex);
    for (auto [d, n] : batch) {
        l.accounts.try_emplace(d);
        l.committed.try_emplace(d);
    }
    auto check = [&] {
        if (l.closed) {
            return Error::Closed;
        }
        if (request.stop.stop_requested()) {
            return Error::Cancelled;
        }
        if (request.deadline != Deadline{} && Clock::now() >= request.deadline) {
            return Error::Timeout;
        }
        bool blocked = false;
        for (auto [d, n] : batch) {
            const auto& a = l.accounts.at(d);
            if (n > a.cap - std::min(a.cap, a.margin)) {
                return Error::RequestTooLarge;
            }
            const bool unknown = (d.kind == Kind::Local || d.kind == Kind::NonLocal) && !a.budget;
            if (n > a.headroom() || (request.optional && (unknown || a.pressure != Pressure::Normal))) {
                blocked = true;
            }
            for (auto* earlier : l.waiters) {
                if (earlier == &batch) {
                    break;
                }
                if (earlier->contains(d)) {
                    blocked = true;
                }
            }
        }
        return blocked ? Error::WouldBlock : Error::None;
    };
    auto error = check();
    if (error == Error::WouldBlock && request.deadline != Deadline{}) {
        auto entry = l.waiters.insert(l.waiters.end(), &batch);
        l.changed.wait_until(lock, request.stop, request.deadline, [&] {
            return check() != Error::WouldBlock;
        });
        error = check();
        l.waiters.erase(entry);
        l.changed.notify_all();
    }
    if (error != Error::None) {
        return {{}, error};
    }
    for (auto [d, n] : batch) {
        auto& a = l.accounts.at(d);
        a.pending += n;
        update(a);
    }
    token.pending_ = std::move(batch);
    token.owner_ = ledger_;
    return {std::move(token)};
}

Reservation& Reservation::operator=(Reservation&& other) noexcept {
    if (this != &other) {
        cancel();
        owner_ = std::move(other.owner_);
        pending_ = std::move(other.pending_);
        task_ = std::move(other.task_);
    }
    return *this;
}

Charge::Charge(uint64_t i, Domain d, uint64_t n, std::string name)
    : id(i), domain(d), bytes(n), task(std::move(name)) {}

Allocation Reservation::commit(Domain d, uint64_t bytes) {
    if (!owner_ || !bytes || !pending_.contains(d) || pending_.at(d) < bytes) {
        return {};
    }
    std::lock_guard lock(owner_->mutex);
    auto charge = std::shared_ptr<Charge>(new Charge(++owner_->next, d, bytes, task_));
    auto& a = owner_->accounts.at(d);
    pending_.at(d) -= bytes;
    a.pending -= bytes;
    a.tracked += bytes;
    owner_->committed.at(d) += bytes;
    if (a.usage) {
        a.growth = add(a.growth, bytes);
    }
    update(a);
    charge->owner = owner_;
    return charge;
}

void Reservation::cancel() {
    auto owner = std::move(owner_);
    if (!owner) {
        return;
    }
    std::lock_guard lock(owner->mutex);
    for (auto [d, n] : pending_) {
        auto& a = owner->accounts.at(d);
        a.pending -= n;
        update(a);
    }
    owner->changed.notify_all();
}

Charge::~Charge() {
    if (!owner) {
        return;
    }
    std::lock_guard lock(owner->mutex);
    auto& a = owner->accounts.at(domain);
    a.tracked -= bytes;
    update(a);
    owner->changed.notify_all();
}

std::map<Domain, Account> ResourceBudget::snapshot() const {
    std::lock_guard lock(ledger_->mutex);
    return ledger_->accounts;
}

uint64_t ResourceBudget::boundary(Domain d) const {
    std::lock_guard lock(ledger_->mutex);
    return ledger_->committed[d];
}

void ResourceBudget::sample(
    Domain d,
    uint64_t sequence,
    uint64_t boundary,
    std::optional<uint64_t> budget,
    std::optional<uint64_t> usage
) {
    std::lock_guard lock(ledger_->mutex);
    auto& a = ledger_->accounts[d];
    if (sequence <= a.sequence) {
        return;
    }
    a.sequence = sequence;
    a.growth = ledger_->committed[d] - boundary;
    a.budget = budget;
    a.usage = usage;
    update(a);
    ledger_->changed.notify_all();
}

void ResourceBudget::close() {
    std::lock_guard lock(ledger_->mutex);
    ledger_->closed = true;
    ledger_->changed.notify_all();
}
} // namespace heisenberg::resource
