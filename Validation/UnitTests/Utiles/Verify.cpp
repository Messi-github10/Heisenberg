#include <TracyFileRead.hpp>
#include <TracyWorker.hpp>
#include <iostream>
#include <memory>
#include <string_view>
#include <cmath>
#include <stdexcept>
using namespace std::literals;

static void require(bool ok, const char* label) {
    if (!ok) throw std::runtime_error(label);
    std::cout << "Verified " << label << '\n';
}

// Offline Tracy timelines store contiguous events in the compact ("magic") vector format.
template<class T, class F>
static void visit(const tracy::Vector<tracy::short_ptr<T>>& timeline, F fn) {
    if (timeline.is_magic()) {
        for (auto& event : reinterpret_cast<const tracy::Vector<T>&>(timeline)) fn(event);
    } else {
        for (auto& event : timeline) fn(*event);
    }
}

int main(int argc, char** argv) try {
    if (argc != 3) return 2;
    auto file = std::unique_ptr<tracy::FileRead>(tracy::FileRead::Open(argv[1]));
    require(bool(file), "readable trace");
    auto worker = std::make_unique<tracy::Worker>(*file);
    const auto& w = *worker;
    auto sourceMatches = [&](const auto& event, std::string_view file) {
        const auto& src = w.GetSourceLocation(event.SrcLoc());
        return src.line > 0 && std::string_view(w.GetString(src.file)).ends_with(file)
            && !std::string_view(w.GetString(src.function)).empty();
    };
    auto plot = [&](const char* name) {
        for (auto p : w.GetPlots()) {
            if (p->type != tracy::PlotType::User || std::string_view(w.GetString(p->name)) != name) continue;
            if (p->format != tracy::PlotValueFormatting::Memory) return false;
            for (auto& item : p->data)
                if (!std::isfinite(item.val) || item.val < 0) return false;
            return p->data.size() >= 2 && (p->max > 0 || name == "GPU/LocalUsage"sv);
        }
        return false;
    };
    if (argv[2] == "gpu"sv || argv[2] == "all"sv) {
        unsigned zones = 0;
        for (auto gpu : w.GetGpuData())
            for (auto& [id, thread] : gpu->threadData)
                visit(thread.timeline, [&](const tracy::GpuEvent& e) {
                    if (w.GetZoneName(e) == "FillBuffer"sv && sourceMatches(e, "Vulkan.cpp")
                        && e.GpuStart() >= 0 && e.GpuEnd() > e.GpuStart()) ++zones;
                });
        require(zones >= 3, "GPU timestamps");
        require(plot("GPU/LocalUsage"), "local GPU usage");
        require(plot("GPU/LocalBudget"), "local GPU budget");
    }
    if (argv[2] != "gpu"sv) {
        bool outer = false, nested = false, background = false, allocation = false;
        for (auto t : w.GetThreadData())
            visit(t->timeline, [&](const tracy::ZoneEvent& e) {
                if (!e.IsEndValid() || e.End() <= e.Start()) return;
                if (w.GetZoneName(e) == "Background"sv) background = true;
                if (w.GetZoneName(e) != "Outer"sv || !e.HasChildren()) return;
                outer = sourceMatches(e, "Test.cpp");
                visit(w.GetZoneChildren(e.Child()), [&](const tracy::ZoneEvent& child) {
                    if (w.GetZoneName(child) == "Inner"sv && child.IsEndValid()) nested = true;
                });
            });
        require(outer && nested && background, "nested CPU and worker zones");
        for (auto& [name, pool] : w.GetMemNameMap()) {
            if (!name || w.GetString(name) != "TestPool"sv || pool->data.size() != 1) continue;
            auto& e = pool->data[0];
            allocation = e.Size() == 16*1024*1024 && e.TimeFree() > e.TimeAlloc() && pool->active.empty();
        }
        require(allocation, "TestPool allocation and free");
        require(plot("Process/WorkingSet"), "working set");
        require(plot("Process/PrivateBytes"), "private bytes");
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Trace validation failed: " << e.what() << '\n';
    return 1;
} catch (...) {
    std::cerr << "Invalid Tracy file\n";
    return 1;
}
