#include "DeviceSelector.hpp"

#include <algorithm>
#include <tuple>

namespace heisenberg::resource {
namespace {
struct Choice {
    const DeviceInfo* gpu{};
    int penalty{};
    bool probe{};

    DeviceId id() const {
        return gpu ? gpu->id : 0;
    }
};

Result<std::vector<Choice>> choices(const Devices& devices, const std::optional<Role>& role, int index) {
    if (!role) {
        return {{{}}};
    }
    auto [policy, id, fallback, change] = *role;
    if (policy == Policy::Software) {
        return index == 1 ? Result<std::vector<Choice>>{{}, Error::InvalidRequest}
                          : Result<std::vector<Choice>>{{{}}};
    }
    bool fixed = policy == Policy::Require || (policy == Policy::Prefer && !change);
    if ((fixed && !id) || (policy == Policy::Require && fallback)) {
        return {{}, Error::InvalidRequest};
    }
    std::vector<Choice> result;
    int matches = 0;
    for (auto& d : devices.items) {
        if (fixed && d.id != id) {
            continue;
        }
        ++matches;
        if (d.software || (index == 1 ? !d.vulkan : !d.d3d)) {
            continue;
        }
        Support support = index == 0 ? d.decode : index == 1 ? d.render : d.encode;
        if (support == Support::Unsupported) {
            continue;
        }
        result.push_back({&d, policy == Policy::Prefer && id != d.id, support == Support::Unknown});
    }
    if (fixed && matches > 1) {
        return {{}, Error::DeviceAmbiguous};
    }
    if (index != 1 && fallback) {
        result.push_back({nullptr, 4});
    }
    if (result.empty()) {
        return {{}, matches ? Error::Unsupported : Error::DeviceMissing};
    }
    return {std::move(result)};
}
} // namespace

Result<std::vector<DevicePlan>> select(const Devices& devices, const DeviceRequest& r) {
    auto decode = choices(devices, r.decode, 0);
    auto render = choices(devices, r.render, 1);
    auto encode = choices(devices, r.encode, 2);
    if (!decode) {
        return {{}, decode.error, "decode"};
    }
    if (!render) {
        return {{}, render.error, "render"};
    }
    if (!encode) {
        return {{}, encode.error, "encode"};
    }
    using Rank = std::tuple<int, int, bool, DeviceId, DeviceId, DeviceId>;
    std::vector<std::pair<Rank, DevicePlan>> candidates;
    for (auto v : render.value) {
        for (auto d : decode.value) {
            for (auto e : encode.value) {
                DevicePlan p{devices.version, d.id(), v.id(), e.id()};
                p.needsProbe = d.probe || v.probe || e.probe;
                int cost = v.gpu && !v.gpu->discrete;
                auto edge = [&](Choice c, bool input) {
                    if (!v.gpu || !(input ? r.decode : r.encode)) {
                        return Transfer::None;
                    }
                    if (!c.gpu) {
                        return Transfer::Software;
                    }
                    auto shared = input ? c.gpu->toRender : c.gpu->toEncode;
                    if (v.id() == c.id() && c.gpu->matched && shared != Support::Unsupported) {
                        p.needsProbe |= shared == Support::Unknown;
                        return Transfer::Shared;
                    }
                    cost += 4;
                    p.needsProbe = true;
                    return Transfer::Host;
                };
                p.input = edge(d, true);
                p.output = edge(e, false);
                if (!r.host && (p.input == Transfer::Host || p.output == Transfer::Host)) {
                    continue;
                }
                candidates.emplace_back(
                    Rank{v.penalty + d.penalty + e.penalty, cost, p.needsProbe, v.id(), d.id(), e.id()}, p
                );
            }
        }
    }
    if (candidates.empty()) {
        return {{}, Error::NoTransferPath};
    }
    std::sort(candidates.begin(), candidates.end(), [](auto& a, auto& b) { return a.first < b.first; });
    std::vector<DevicePlan> plans;
    for (auto& [rank, plan] : candidates) {
        plans.push_back(plan);
    }
    return {std::move(plans)};
}
} // namespace heisenberg::resource
