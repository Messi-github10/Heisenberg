#include <ResourceSystem/ResourceSystem.hpp>
#include <algorithm>
#include <barrier>
#include <fstream>
#include <iostream>
#include <thread>
#include <set>
using namespace heisenberg::resource;

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Supply output CSV path\n";
        return 2;
    }
    std::ofstream csv(argv[1]);
    if (!csv) return 2;
    csv << "operation,workers,worker,index,adapter,generation,ns\n";
    auto& system = applicationResources();
    auto start = Clock::now();
    auto first = system.videoDevice(Api::Vulkan);
    if (!first) {
        std::cerr << first.detail;
        return 1;
    }
    auto ns = [](Deadline start) {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    };
    auto key = first.value.key();
    csv << "cold,1,0,0," << key.id << ',' << key.generation << ',' << ns(start) << '\n';
    for (auto& device : system.devices().items)
        std::cout << device.id << " " << device.name << " matched=" << device.matched << "\n";
    for (int count : {1, 4, 16}) {
        std::barrier gate(count);
        std::atomic<bool> failed{};
        std::vector<std::vector<int64_t>> samples(count);
        std::vector<std::jthread> workers;
        for (int w = 0; w < count; ++w)
            workers.emplace_back([&, w] {
                auto& times = samples[w];
                times.reserve(10000);
                gate.arrive_and_wait();
                for (int i = 0; i < 10000; ++i) {
                    auto before = Clock::now();
                    {
                        auto device = system.acquire(key.id, key.api);
                        if (!device || device.value.key() != key) failed = true;
                    }
                    times.push_back(ns(before));
                }
            });
        workers.clear();
        if (failed) return 1;
        std::vector<int64_t> combined;
        for (int w = 0; w < count; ++w) {
            size_t i = 0;
            for (auto t : samples[w]) {
                combined.push_back(t);
                csv << "warm," << count << ',' << w << ',' << i++ << ',' << key.id << ',' << key.generation
                    << ',' << t << '\n';
            }
        }
        std::sort(combined.begin(), combined.end());
        std::cout << count << " workers, P50/P95/P99 ns";
        for (size_t p : {50, 95, 99})
            std::cout << ' ' << combined[combined.size() * p / 100 - 1];
        std::cout << '\n';
    }
    // Identical byte requests with caching enabled and bypassed. Count
    // distinct underlying allocations, including the first pool miss.
    for (bool direct : {true, false}) {
        std::set<uint64_t> ids;
        for (int i = 0; i < 10000; ++i) {
            const auto before = Clock::now();
            uint64_t id;
            {
                auto block = system.borrowCpu({65536, 64, 64, false, direct});
                if (!block) return 1;
                id = block.value.id;
            }
            const auto elapsed = ns(before);
            ids.insert(id);
            csv << (direct ? "direct" : "pool") << ",1,0," << i << ",0," << id << ',' << elapsed << '\n';
        }
        std::cout << (direct ? "direct" : "pool") << " allocations " << ids.size() << '\n';
        if (ids.size() != (direct ? 10000u : 1u)) return 1;
    }
    for (int i = 0; i < 100; ++i) {
        auto before = Clock::now();
        system.sample();
        auto elapsed = ns(before);
        csv << "sample,1,0," << i << ",0,0," << elapsed << '\n';
    }
    auto pressure = system.reserve({{Domain{}, system.config().cpuLimit * 96 / 100}});
    if (!pressure) return 1;
    system.sample();
    if (system.allowPrefetch() || system.snapshot().idleCpu) return 1;
    pressure.value.cancel();
    system.sample();
    first.value = {};
    if (!system.shutdown().empty()) return 1;
    for (auto& [domain, account] : system.snapshot().accounts)
        if (account.tracked || account.pending) return 1;
    return csv.flush() ? 0 : 1;
}
