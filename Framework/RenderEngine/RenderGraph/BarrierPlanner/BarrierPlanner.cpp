#include "BarrierPlanner.hpp"

namespace heisenberg::RenderGraph {

namespace {
std::optional<Hazard> hazard(hw::Access src, hw::Access dst) {
    if (writes(src)) {
        return writes(dst) ? Hazard::WAW : Hazard::RAW;
    }
    if (writes(dst)) {
        return Hazard::WAR;
    }
    if (src != dst) {
        return Hazard::Transition;
    }
    return {};
}

struct Segment {
    Range range;
    hw::Access state;
    uint32_t step;
};
} // namespace

BarrierPlan BarrierPlanner::plan(std::span<const PassNode> passes, const AllocationPlan& allocation) {
    BarrierPlan result;
    result.steps.resize(std::max<size_t>(1, passes.size()));
    std::vector<std::vector<Segment>> history(allocation.slots.size());
    std::vector<NodeId> occupant(allocation.slots.size(), invalid);
    std::vector<bool> switched(allocation.slots.size());
    for (uint32_t i = 0; i < passes.size(); ++i) {
        auto& before = result.steps[i].before;
        for (const auto& a : passes[i].accesses) {
            const auto& life = allocation.lifetimes[a.node];
            auto slot = life.slot;
            auto& previous = history[slot];
            if (occupant[slot] != invalid && occupant[slot] != life.root) {
                before.push_back({slot, {}, previous.back().state, a.state, Hazard::Alias});
                previous.clear();
                switched[slot] = true;
            }
            occupant[slot] = life.root;
            // Keep untouched fragments so a partial read does not erase the last writer elsewhere.
            std::vector<Segment> next;
            auto cursor = a.range.offset;
            auto first = [&](uint64_t end) {
                if (cursor < end && !switched[slot]) {
                    result.first.push_back({i, slot, {cursor, end - cursor}, a.state});
                }
            };
            for (auto s : previous) {
                if (!s.range.overlaps(a.range)) {
                    next.push_back(s);
                    continue;
                }
                auto begin = std::max(a.range.offset, s.range.offset);
                auto end = std::min(a.range.end(), s.range.end());
                first(begin);
                cursor = end;
                if (s.step != i) {
                    if (auto h = hazard(s.state, a.state)) {
                        before.push_back({slot, {begin, end - begin}, s.state, a.state, *h});
                    }
                }
                if (s.range.offset < begin) {
                    next.push_back({{s.range.offset, begin - s.range.offset}, s.state, s.step});
                }
                if (s.range.end() > end) {
                    next.push_back({{end, s.range.end() - end}, s.state, s.step});
                }
            }
            first(a.range.end());
            next.push_back({a.range, a.state, i});
            std::ranges::sort(next, {}, [](const Segment& s) { return s.range.offset; });
            previous.swap(next);
        }
    }
    for (uint32_t slot = 0; slot < history.size(); ++slot) {
        const auto& physical = allocation.slots[slot];
        // Keep gaps for handoff of partial or pass-through imports. The segments are sorted.
        uint64_t cursor = 0;
        auto gap = [&](uint64_t end) {
            if (physical.external != invalid && cursor < end) {
                result.untouched.emplace_back(slot, Range{cursor, end - cursor});
            }
        };
        for (auto s : history[slot]) {
            gap(s.range.offset);
            result.last.push_back({s.step, slot, s.range, s.state});
            cursor = s.range.end();
        }
        if (auto* b = std::get_if<hw::BufferDescriptor>(&physical.spec)) {
            gap(b->size);
        } else {
            gap(std::get<hw::TextureDescriptor>(physical.spec).levels);
        }
    }
    return result;
}

std::vector<BarrierStep>
BarrierPlanner::resolve(const BarrierPlan& plan, std::span<const BoundaryState> states) {
    auto steps = plan.steps;
    for (auto [slot, range] : plan.untouched) {
        if (slot >= states.size()) {
            throw std::invalid_argument("Missing handoff state");
        }
        auto& s = states[slot];
        if (s.initial && s.final && s.initial != s.final) {
            steps.back().after.push_back({slot, range, *s.initial, *s.final, *hazard(*s.initial, *s.final)});
        }
    }
    for (auto& b : plan.first) {
        if (b.slot >= states.size()) {
            throw std::invalid_argument("Missing initial state");
        }
        if (auto src = states[b.slot].initial) {
            if (auto h = hazard(*src, b.state)) {
                steps[b.step].before.push_back({b.slot, b.range, *src, b.state, *h});
            }
        }
    }
    for (auto& b : plan.last) {
        if (b.slot >= states.size()) {
            throw std::invalid_argument("Missing final state");
        }
        if (auto dst = states[b.slot].final) {
            if (auto h = hazard(b.state, *dst)) {
                steps[b.step].after.push_back({b.slot, b.range, b.state, *dst, *h});
            }
        }
    }
    return steps;
}

} // namespace heisenberg::RenderGraph
