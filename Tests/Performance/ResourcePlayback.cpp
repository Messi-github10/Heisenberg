#include <ResourceSystem/Runtime/GpuRuntime.hpp>
#include <Composition/CompositionBuilder.hpp>
#include <Composition/CompositionExecutor.hpp>
#include <Export/ExportSession.hpp>
#include <RenderEngine/RenderEngine.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#ifndef RESOURCE_BASELINE
#include <ResourceSystem/ResourceSystem.hpp>
#include <windows.h>
#endif

using namespace heisenberg;
using namespace heisenberg::renderer;
using Timer = std::chrono::steady_clock;

static int run(char** argv, const std::string& path) {
    const int height = std::stoi(argv[2]), count = std::stoi(argv[3]);
    if (std::filesystem::exists(path + ".csv") || std::filesystem::exists(path + ".mp4")) return 2;
    std::ofstream csv(path + ".csv");
    if (!csv) return 2;
    csv << "request,frame,layers,latency_ns,queue_ns,exported,peak_frames,peak_bytes\n";
    Timeline timeline;
    timeline.id = "benchmark";
    timeline.width = height * 16 / 9;
    timeline.height = height;
    timeline.fps = 24;
    MediaManifest manifest;
    ColorSettings color;
    for (int i = 0; i < count; ++i) {
        Track track;
        track.id = "track" + std::to_string(i);
        Clip clip;
        clip.id = "clip" + std::to_string(i);
        clip.mediaRef = "source" + std::to_string(i);
        clip.durationFrames = 96;
        clip.opacity = i == count - 1 ? 1.0 : 0.5;
        track.clips.push_back(clip);
        timeline.tracks.push_back(track);
        MediaManifestEntry entry;
        entry.id = clip.mediaRef;
        entry.duration = 4;
        entry.source.path = std::filesystem::absolute(argv[1]).string();
        if (!manifest.add(entry)) return 1;
        color.inputColorSpaces[entry.id] = "Rec.1886 Rec.709 - Display";
    }
    ExportSessionConfig config;
    std::string error;
    if (!CompositionBuilder::build(timeline, manifest, "", color, config.plan, &error))
        throw std::runtime_error(error);
    auto& target = config.output.targets.emplace_back();
    target.outputPath = std::filesystem::absolute(path + ".mp4").string();
    target.audio.clear();
    target.gop = 24;
    target.threads = 4;
    target.preset = "ultrafast";
    target.crf = 18;
    config.output.hardwareDecode = true;
    config.output.allowDecodeFallback = false;
    CompositionExecutor executor;
    CompositionExecutor::Options options;
    options.hardwareDecode = true;
    options.allowFallback = false;
    options.parallel = true;
    auto opened = executor.open(config.plan, options);
    if (!opened) throw std::runtime_error(opened.error);
    RenderEngine preview;
    if (!preview.initialize(&error)) throw std::runtime_error(error);
    ExportSession session(std::move(config));
    const auto begin = Timer::now();
    auto start = session.start().get();
    if (start.status != ExportStartStatus::Ready) throw std::runtime_error(start.error);
    auto done = std::async(std::launch::async, [&] {
        session.wait();
        return Timer::now();
    });
    std::vector<int64_t> times;
    for (int i = 0; i < 48; ++i) {
        int pos = i < 24 ? i : (i % 2 ? 95 - i : i);
        auto before = Timer::now();
        auto frame = executor.videoFrame(pos);
        if (!frame || frame.value.layers.size() != count)
            throw std::runtime_error("Missing layer " + frame.error);
        RenderRequest req;
        req.plan = &executor.plan();
        req.immutablePlan = frame.value.plan;
        req.targetFrame = pos;
        req.layers = frame.value.layers;
        req.strict = true;
        auto result = preview.renderOutput(req, {}, &error);
        if (!result || !preview.download(result, DownloadFormat::RgbaFloat, &error))
            throw std::runtime_error(error);
        times.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(Timer::now() - before).count());
        auto p = session.progress();
        csv << i << ',' << pos << ',' << count << ',' << times.back() << ',' << frame.value.queueNs << ','
            << p.renderedFrames << ',' << p.peakFrames << ',' << p.peakQueueBytes << '\n';
    }
    double seconds = std::chrono::duration<double>(done.get() - begin).count();
    auto result = session.result();
    if (!result.succeeded() || result.statistics.renderedFrames != 96 || executor.statistics().fallbacks)
        throw std::runtime_error("Export or decode failed " + result.error);
    std::sort(times.begin(), times.end());
    std::cout << "result," << height << ',' << count << ',' << times[45] / 1e6 << ',' << 96 / seconds << ','
              << result.statistics.peakFrames << ',' << result.statistics.peakQueueBytes << ','
              << result.targets.at(0).encoder << '\n';
    return csv.flush() ? 0 : 1;
}

int main(int argc, char** argv) try {
    if (argc != 5 && argc != 6) {
        std::cerr << "ResourcePlayback clip.mp4 height tracks output-prefix [soak-seconds]\n";
        return 2;
    }
#ifndef RESOURCE_BASELINE
    resource::ResourceSystem system({}, heisenberg::renderer::createGpuDeviceProvider());
    resource::ApplicationResources binding(system);
    system.sample();
    int rc = 0;
    if (argc == 6) {
        const auto duration = std::chrono::seconds(std::stoll(argv[5]));
        if (duration.count() <= 0) return 2;
        const std::string prefix = argv[4];
        if (std::filesystem::exists(prefix + ".memory.csv")) return 2;
        std::ofstream metrics(prefix + ".memory.csv");
        if (!metrics) return 2;
        metrics << "cycle,elapsed_s,handles,working_set,private,idle_cpu,tracked,pending,local_usage\n";
        auto startTime = Timer::now();
        std::jthread monitor([&](std::stop_token stop) { system.monitor(stop); });
        for (int i = 0; Timer::now() - startTime < duration; ++i) {
            auto name = prefix + "-" + std::to_string(i);
            if (run(argv, name)) return 1;
            // Discard only this iteration's generated movie. Keep raw timings.
            std::filesystem::remove(name + ".mp4");
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            system.sample();
            auto snap = system.snapshot();
            DWORD handles = 0;
            if (!GetProcessHandleCount(GetCurrentProcess(), &handles)) return 1;
            uint64_t tracked = 0, pending = 0, usage = 0;
            for (auto& [domain, account] : snap.accounts) {
                if (domain.kind == resource::Kind::Local) usage += account.usage.value_or(0);
                if (domain.kind == resource::Kind::Cpu || domain.kind == resource::Kind::Local ||
                    domain.kind == resource::Kind::NonLocal)
                    tracked += account.tracked;
                else if (account.tracked)
                    return 1;
                pending += account.pending;
            }
            metrics << i << ',' << std::chrono::duration<double>(Timer::now() - startTime).count() << ','
                    << handles << ',' << snap.workingSet << ',' << snap.privateBytes << ',' << snap.idleCpu
                    << ',' << tracked << ',' << pending << ',' << usage << std::endl;
            if (!metrics || pending) return 1;
        }
    } else {
        rc = run(argv, argv[4]);
    }
    auto snapshot = system.snapshot();
    std::cout << "devices," << snapshot.lastInput.id << ',' << snapshot.vulkan.id << ','
              << int(snapshot.lastTransfer) << '\n';
    if (!system.shutdown(Timer::now() + std::chrono::seconds(3)).empty()) return 1;
    for (auto& [domain, account] : system.snapshot().accounts)
        if (account.tracked || account.pending) return 1;
    return rc;
#else
    return argc == 5 ? run(argv, argv[4]) : 2;
#endif
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
