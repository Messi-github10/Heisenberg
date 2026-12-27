#include "MultiOutputConsumer.hpp"
#include <Export/Queue/FrameQueue.hpp>
#include <ResourceSystem/ResourceSystem.hpp>
#include <algorithm>
#include <numeric>
#include <set>
extern "C" {
#include <libavutil/frame.h>
}

namespace heisenberg {
namespace {
struct VideoBatch {
    struct Delivery {
        AvformatConsumer* output;
        int64_t end;
        std::shared_ptr<AVFrame> gpu;
    };
    int64_t projectFrame;
    std::vector<Delivery> deliveries;
    std::map<Conversion, std::shared_ptr<AVFrame>> converted;
};
} // namespace
std::unique_ptr<IExportConsumer> prepareFileConsumer(ResolvedExportConfiguration& resolved,
                                                     const TimelineSettings& project, ExportProgressTracker& tracker,
                                                     ExportResult& result, const VideoPassState* passes) {
    return std::make_unique<MultiOutputConsumer>(resolved, project, tracker, result, passes);
}

MultiOutputConsumer::MultiOutputConsumer(ResolvedExportConfiguration& c, const TimelineSettings& project,
                                         ExportProgressTracker& tracker, ExportResult& result,
                                         const VideoPassState* passes)
    : config_(c), project_(project), tracker_(tracker), result_(result) {
    auto& p = tracker.current;
    p.targets.assign(c.targets.size(), {});
    for (size_t i = 0; i < c.targets.size(); ++i) p.targets[i].path = c.targets[i].settings.outputPath;
    p.peakQueueBytes = c.audioBytes + c.auxiliaryBytes;
    for (size_t i = 0; i < c.targets.size(); ++i) {
        try {
            outputs_.push_back(std::make_unique<AvformatConsumer>(c.targets[i], project, p.targets[i], result,
                                                                  passes ? p.pass : 0, passes ? passes->path(i) : ""));
            if (c.targets[i].settings.video && !outputs_.back()->usesGpuInput()) {
                const auto format = outputs_.back()->conversion();
                auto& input = minimumInputs_[format];
                if (!input) input = VideoEncoder::reserveInput(format.width, format.height, format.nv12);
            }
            result.targets[i].encoder = c.targets[i].encoder;
            result.targets[i].encoderLuid = c.targets[i].encoderLuid;
        } catch (const std::exception& error) {
            result.targets[i].error = error.what();
            throw;
        }
    }
    tracker.update();
}
void MultiOutputConsumer::open(size_t i, void* stagingHandle) {
    outputs_.at(i)->open(stagingHandle);
}

void MultiOutputConsumer::run(IExportSource& source, const std::function<void()>& checkpoint, std::stop_token stop) {
    FrameQueue<VideoBatch> queue(config_.window);
    auto& stats = tracker_.current;
    const auto& clock = config_.targets.front().timeline;
    const int rate = project_.sampleRate();
    const bool audio = config_.audioBytes && stats.pass == stats.passes;
    int64_t sample = audio ? clock.sampleStart(rate) : 0;
    int64_t end = audio ? sample + clock.samples(rate) : 0;
    std::set<std::string> buses;
    // Start filters on a common phase of the two sample grids. Extra input
    // is clipped independently per output, never counted as accepted PCM.
    for (const auto& t : config_.targets)
        for (const auto& a : t.settings.audio) {
            buses.insert(a.bus);
            if (!audio || a.sampleRate == rate) continue;
            const int period = rate / std::gcd(rate, a.sampleRate);
            sample = clock.sampleStart(rate) / period * period;
        }
    auto mixUntil = [&](int64_t boundary) {
        while (sample < boundary) {
            checkpoint();
            result_.stage = "mix audio";
            const int64_t next = sample + std::min<int64_t>(2048, boundary - sample);
            for (const auto& bus : buses) {
                const auto pcm = source.audioSamples(bus, sample, next);
                for (auto& target : outputs_) target->audio(bus, *pcm);
            }
            const auto absoluteFrame =
                av_rescale_q_rnd(sample, {1, rate}, av_inv_q(project_.frameRate().toAVRational()), AV_ROUND_DOWN);
            for (auto& target : outputs_) target->subtitles(absoluteFrame - clock.begin());
            sample = next;
        }
    };
    std::shared_ptr<VideoBatch> pending;
    IExportSource::CpuTicket ticket;
    auto dispatch = [&] {
        if (!pending) return;
        if (!ticket) {
            queue.submitReady(std::move(pending));
            return;
        }
        auto master = ticket();
        ticket = {};
        stats.readbackBytes += uint64_t(master->width) * master->height * 8;
        queue.submit(std::move(pending), [master = std::move(master)](VideoBatch& task) mutable {
            for (auto& [format, dst] : task.converted)
                dst = VideoEncoder::prepareInto(*master, format.width, format.height, format.nv12,
                                                std::move(dst));
            // Release the mapped slot before the job publishes its result.
            master.reset();
        });
    };
    while (config_.window) {
        // Under pressure finish already accepted frames in order before
        // admitting more. Never discard the pending readback or its ticket.
        const auto depth = resource::applicationResources().allowPrefetch() ? config_.window : 1;
        while (queue.size() + bool(pending) < depth) {
            int64_t frame = INT64_MAX;
            for (const auto& output : outputs_) frame = std::min(frame, output->nextFrame());
            if (frame == INT64_MAX) break;
            checkpoint();
            result_.stage = "render";
            auto batch = std::make_shared<VideoBatch>();
            batch->projectFrame = frame;
            for (auto& output : outputs_)
                if (output->nextFrame() == frame) {
                    batch->deliveries.push_back({output.get(), output->reserve(frame)});
                    if (output->usesGpuInput()) continue;
                    const auto format = output->conversion();
                    auto [entry, inserted] = batch->converted.try_emplace(format);
                    auto& input = minimumInputs_.at(format);
                    if (inserted && input.use_count() == 1 && av_frame_is_writable(input.get()))
                        entry->second = input;
                }
            // Convert the preceding frame while decoding and rendering this one.
            // Its readback could already progress during the previous encode.
            dispatch();
            auto next = source.videoFrame(frame);
            ++stats.renderedFrames;
            for (auto& delivery : batch->deliveries)
                if (delivery.output->usesGpuInput()) delivery.gpu = delivery.output->prepareGpu(next);
            if (!batch->converted.empty()) ticket = source.download(next);
            pending = std::move(batch);
            stats.peakFrames = std::max(stats.peakFrames, queue.size() + 1);
            stats.peakGpuFrameBytes = stats.peakFrames * config_.gpuBytesPerSlot;
            stats.peakQueueBytes =
                config_.audioBytes + config_.auxiliaryBytes + stats.peakFrames * config_.bytesPerSlot;
        }
        if (!queue.size()) dispatch();
        if (!queue.size()) break;
        if (end) mixUntil(std::min(end, project_.audioSamplePosition(queue.front().projectFrame)));
        checkpoint();
        result_.stage = "convert";
        const auto& batch = queue.receive(stop);
        for (auto& target : outputs_) target->subtitles(batch.projectFrame - clock.begin());
        for (const auto& delivery : batch.deliveries) {
            checkpoint();
            const auto& input = delivery.gpu ? delivery.gpu : batch.converted.at(delivery.output->conversion());
            delivery.output->video(*input, delivery.end);
        }
        queue.acknowledge();
    }
    mixUntil(end);
    for (auto& target : outputs_) target->endInput();
    checkpoint();
}
void MultiOutputConsumer::drain(const std::function<void()>& check) {
    for (auto& target : outputs_) {
        check();
        target->drain();
    }
}
void MultiOutputConsumer::finish(const std::function<void()>& check) {
    for (auto& target : outputs_) {
        check();
        target->finish();
    }
}
} // namespace heisenberg
