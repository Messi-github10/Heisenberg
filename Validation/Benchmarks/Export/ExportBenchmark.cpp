#include <Composition/CompositionBuilder.hpp>
#include <Export/ExportSession.hpp>
#include <chrono>
#include <iostream>

using namespace heisenberg;
using Clock = std::chrono::steady_clock;
int main(int argc, char** argv) {
    if (argc != 7) return 2;
    const auto begin = Clock::now();
    const int frames = std::stoi(argv[4]);
    Timeline timeline;
    timeline.id = "export-benchmark";
    timeline.width = std::stoi(argv[5]);
    timeline.height = std::stoi(argv[6]);
    timeline.fps = 30;
    Track track;
    track.id = "video";
    Clip clip;
    clip.id = "clip";
    clip.mediaRef = "source";
    clip.durationFrames = frames;
    track.clips.push_back(clip);
    timeline.tracks.push_back(track);
    MediaManifest manifest;
    MediaManifestEntry entry;
    entry.id = "source";
    entry.duration = frames / 30.;
    entry.source.path = argv[1];
    entry.hasAudio = true;
    if (!manifest.add(entry)) return 2;
    ColorSettings color;
    color.inputColorSpaces["source"] = "Rec.1886 Rec.709 - Display";
    ExportSessionConfig config;
    std::string error;
    if (!CompositionBuilder::build(timeline, manifest, "", color, config.plan, &error)) {
        std::cerr << error;
        return 1;
    }
    config.output.maxFramesInFlight = std::stoi(argv[3]);
    config.output.parallelDecode = false;
    auto& output = config.output.targets.emplace_back();
    output.outputPath = argv[2];
    output.gop = 60;
    output.threads = 1;
    output.crf = 18;
    auto closed = Clock::now();
    ExportSession session(std::move(config), {[&](const auto& p) {
                              if (p.state == ExportState::Committing) closed = Clock::now();
                          }});
    const auto started = Clock::now();
    auto backend = session.start().get();
    const auto ready = Clock::now();
    session.wait();
    auto end = Clock::now();
    auto result = session.result();
    if (!result.succeeded()) {
        std::cerr << result.stage << ": " << result.error;
        return 1;
    }
    auto us = [](auto t) { return std::chrono::duration_cast<std::chrono::microseconds>(t).count(); };
    std::cout << "EXPORT " << us(started - begin) << ' ' << us(ready - started) << ' ' << us(closed - started) << ' '
              << us(end - closed) << ' ' << result.statistics.peakQueueBytes << ' ' << result.statistics.readbackBytes
              << ' ' << backend.resolved.targets.front().encoder << std::endl;
    return 0;
}
