#include <RenderEngine/ColorManagement/Output/OutputTransform.hpp>
#include "IPreviewer.hpp"

#include <Output/OutputSystem.hpp>
#include <Resources/ResourceSystem.hpp>

#include "VideoEngine.hpp"

#include <Composition/CompositionBuilder.hpp>
#include <RenderEngine/RenderEngine.hpp>

#include <atomic>
#include <mutex>

#include "RenderEngine/MultithreadedRendering/RenderThread/RenderThread.hpp"

#include <Resources/Runtime/GpuRuntime.hpp>

#include <Utiles/Logger/Logger.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>
#include <variant>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

namespace heisenberg {
namespace {

using Clock = std::chrono::steady_clock;

double elapsedMs(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

class Previewer final : public IPreviewer {
  public:
    Previewer() {
        playback_ = std::make_unique<VideoEngine>();
        bindPlayback();
        // Hold the event gate only for enqueueing. Native presentation and
        // teardown both belong to the render thread, including during loss.
        deviceEvents_ = resource::applicationResources().subscribe([this, weak = std::weak_ptr(events_)](
                                                                       const resource::Event& event
                                                                   ) {
            using Type = resource::Event::Type;
            if (event.type != Type::Memory && (!renderer::isRenderDevice(event.key) ||
                                               (event.type != Type::Lost && event.type != Type::Recovered))) {
                return;
            }
            auto gate = weak.lock();
            if (!gate) {
                return;
            }
            std::lock_guard lock(gate->lifetime);
            if (!gate->alive || (event.type == Type::Memory && !gate->waitingForDevice)) {
                return;
            }
            render_.post([this, key = event.key, type = event.type] {
                if (!events_->alive) {
                    return;
                }
                if (type != Type::Lost) {
                    if (!events_->waitingForDevice || !surface_) {
                        return;
                    }
                    // Another preview or export may still be draining. Retry
                    // on a recovery event or a later sample, never per frame.
                    retrySurface(surface_, videoWidth_, videoHeight_);
                    return;
                }
                if (renderKey_ != key) {
                    return;
                }
                auto* surface = surface_;
                const int width = videoWidth_, height = videoHeight_;
                detachWindowOnRenderThread();
                renderEngine_.reset();
                renderKey_ = {};
                if (!surface || !events_->alive) {
                    return;
                }
                attemptsLeft_ = 3;
                retrySurface(surface, width, height);
            });
        });
        render_.start([this] {
            if (!playback_) {
                return 2;
            }
            int waitMs = 2;
            const auto pump = playback_->pumpFrame(waitMs);
            if (pump == VideoEngine::Pump::Paused || pump == VideoEngine::Pump::Ended) {
                return -1;
            }
            return waitMs;
        });
    }

    ~Previewer() override {
        shutdown();
    }

    void setTaskDispatcher(TaskDispatcher dispatcher) override {
        std::lock_guard lock(events_->mutex);
        events_->dispatcher = std::move(dispatcher);
    }

    void setListener(Listener* listener) override {
        events_->listener.store(listener, std::memory_order_release);
    }

    void attachWindow(void* nativeSurface, int w, int h) override {
        if (!nativeSurface) {
            LOG_ERROR("IPreviewer: native surface is null");
            return;
        }
        const int width = w > 0 ? w : 640;
        const int height = h > 0 ? h : 360;
        render_.post([this, nativeSurface, width, height] {
            attachWindowOnRenderThread(nativeSurface, width, height);
        });
    }

    void detachWindow() override {
        render_.postSync([this] { detachWindowOnRenderThread(); });
    }

    void notifyPresented(const DecodedFrame& packet, bool presented) {
        if (!presented || !playback_->isCurrentFrame(packet)) {
            return;
        }
        const auto generation = packet.generation;
        const double seconds = packet.targetPosition * packet.targetTimeBase.toDouble();
        events_->generation.store(playback_->snapshot().generation, std::memory_order_release);
        notifyListener([seconds](Listener& listener) { listener.onFramePresented(seconds); }, generation);
    }

    void reportMonitor() {
        auto status = videoOutput_->monitorStatus();
        if (monitorStatus_ == status) {
            return;
        }
        monitorStatus_ = status;
        notifyListener([status](Listener& listener) { listener.onMonitorChanged(status); });
    }

    void setPreviewDivisor(unsigned divisor) override {
        if (divisor != 1 && divisor != 2 && divisor != 4) {
            return;
        }
        render_.post([this, divisor] {
            if (divisor == previewDivisor_) {
                return;
            }
            previewDivisor_ = divisor;
            renderPacket();
        });
    }

    void refreshMonitor(output::MonitorMode mode) override {
        render_.post([this, mode] {
            if (!videoOutput_ || !videoOutput_->hasSurface()) {
                return;
            }
            if (videoOutput_->refreshMonitor(mode) && lastRendered_ && lastPacket_ &&
                playback_->isCurrentFrame(*lastPacket_)) {
                const bool presented = videoOutput_->present(lastRendered_);
                notifyPresented(*lastPacket_, presented);
            }
            reportMonitor();
        });
    }

    void resize(int w, int h) override {
        render_.post([this, w, h] {
            if (!renderEngine_ || !videoOutput_->hasSurface()) {
                return;
            }
            videoOutput_->resize(w, h);
            videoWidth_ = w;
            videoHeight_ = h;
            if (lastRendered_ && lastPacket_ && playback_->isCurrentFrame(*lastPacket_)) {
                const bool presented = videoOutput_->present(lastRendered_);
                notifyPresented(*lastPacket_, presented);
                reportMonitor();
            } else {
                presentCurrentFrame();
            }
        });
    }

    void open(const std::string& path) override {
        openSource(path, ColorSettings{}, {});
    }

    void
    openSource(const std::string& path, const ColorSettings& settings, const std::string& mediaRef) override {
        std::string error;
        if (!validateColorSettings(settings, &error) || !supportedColorSettings(settings)) {
            if (error.empty()) {
                error = "Unsupported preview source color settings";
            }
            notifyListener([error](Listener& listener) { listener.onOpenFailed(error); });
            return;
        }
        render_.post([this, path, settings, mediaRef] {
            if (playback_) {
                // Drop the paused source before opening another decoder pool.
                lastPacket_.reset();
                lastRendered_ = {};
                playback_->open(path);
            }
            sourceColorSettings_ = settings;
            sourceMediaRef_ = mediaRef;
            sourceColorGeneration_ = playback_ ? playback_->snapshot().generation : 0;
            resetPresentation();
        });
    }

    void updateSourceColorSettings(const ColorSettings& settings) override {
        std::string error;
        if (!validateColorSettings(settings, &error) || !supportedColorSettings(settings)) {
            if (error.empty()) {
                error = "Unsupported preview source color settings";
            }
            notifyListener([error](Listener& listener) { listener.onRenderFailed(error); });
            return;
        }
        render_.post([this, settings] {
            if (!sourceColorGeneration_ || settings == sourceColorSettings_) {
                return;
            }
            sourceColorSettings_ = settings;
            reportedDiagnostics_.clear();
            if (lastPacket_ && lastPacket_->sourceMode) {
                renderPacket();
            }
        });
    }

    void openPlaylist(const std::string& path) override {
        if (playback_) {
            playback_->openPlaylist(path);
        }
        resetPresentation();
    }

    void openTimeline(
        const Timeline& timeline,
        const MediaManifest& manifest,
        const std::string& projectDir
    ) override {
        if (playback_) {
            playback_->openTimeline(timeline, manifest, projectDir);
        }
        resetPresentation();
    }

    void openComposition(const CompositionPlan& plan, int64_t initialFrame) override {
        if (playback_) {
            playback_->openComposition(plan, initialFrame);
        }
        // Inspector edits reopen the composition on every preview update.
        // Keep warning deduplication independent of grading and playhead changes.
        DiagnosticInputs inputs{plan.colorSettings};
        for (const auto& track : plan.tracks) {
            for (const auto& clip : track.clips) {
                inputs.sources.emplace(clip.mediaRef, clip.sourcePath);
            }
        }
        resetPresentation(std::move(inputs));
    }

    void close() override {
        if (playback_) {
            playback_->close();
        }
        resetPresentation();
    }

    void play() override {
        if (playback_) {
            playback_->play();
            events_->generation.store(playback_->snapshot().generation, std::memory_order_release);
        }
        render_.setPlaying(playback_ && playback_->snapshot().state == State::Playing);
    }

    void pause() override {
        if (playback_) {
            playback_->pause();
        }
        render_.setPlaying(false);
    }

    void togglePlayPause() override {
        if (playback_) {
            playback_->togglePlayPause();
            events_->generation.store(playback_->snapshot().generation, std::memory_order_release);
        }
        render_.setPlaying(playback_ && playback_->snapshot().state == State::Playing);
    }

    void seek(double seconds) override {
        if (playback_) {
            playback_->seek(seconds);
            events_->generation.store(playback_->snapshot().generation, std::memory_order_release);
        }
    }

    void beginScrub() override {
        if (playback_) {
            playback_->beginScrub();
        }
    }

    void scrubToFrame(int64_t frameIndex) override {
        if (playback_) {
            playback_->scrubToFrame(frameIndex);
            events_->generation.store(playback_->snapshot().generation, std::memory_order_release);
        }
    }

    void endScrub(int64_t frameIndex) override {
        if (playback_) {
            playback_->endScrub(frameIndex);
            events_->generation.store(playback_->snapshot().generation, std::memory_order_release);
        }
    }

    void stepForward(int frames) override {
        if (playback_) {
            playback_->stepForward(frames);
            events_->generation.store(playback_->snapshot().generation, std::memory_order_release);
        }
    }

    void stepBackward(int frames) override {
        if (playback_) {
            playback_->stepBackward(frames);
            events_->generation.store(playback_->snapshot().generation, std::memory_order_release);
        }
    }

    void goToStart() override {
        if (playback_) {
            playback_->goToStart();
            events_->generation.store(playback_->snapshot().generation, std::memory_order_release);
        }
    }

    void goToEnd() override {
        if (playback_) {
            playback_->goToEnd();
            events_->generation.store(playback_->snapshot().generation, std::memory_order_release);
        }
    }

    void setHardwareDecode(bool enabled) override {
        if (playback_) {
            playback_->setHardwareDecode(enabled);
        }
    }

    void openEffectGraph(const std::string& path) override {
        render_.post([this, path] {
            std::string error;
            if (!loadEffectGraph(path, &error)) {
                LOG_ERROR("IPreviewer: effect graph load failed: {}", error);
                notifyListener([error](Listener& listener) { listener.onEffectGraphFailed(error); });
                return;
            }
            LOG_INFO("IPreviewer: loaded effect graph '{}'", path);
        });
    }

    bool setNodeParameter(uint64_t nodeId, const std::string& name, float value) override {
        bool success = false;
        render_.postSync([this, nodeId, name, value, &success] {
            if (!renderEngine_) {
                return;
            }
            success = renderEngine_->setNodeParameter(nodeId, name, value);
            if (success) {
                graphDocument_ = renderEngine_->effectGraphSnapshot();
            }
            if (success) {
                presentCurrentFrame();
            }
        });
        return success;
    }

    bool setFilterParameter(const std::string& filterId, const std::string& name, float value) override {
        const uint64_t nodeId = findNodeByFilterId(filterId);
        return nodeId != 0 && setNodeParameter(nodeId, name, value);
    }

    bool
    getFilterParameter(const std::string& filterId, const std::string& name, float& value) const override {
        bool success = false;
        render_.postSync([this, &success, &value, filterId, name] {
            for (const auto& node : graphDocument_.nodes()) {
                if (node.filterId != filterId) {
                    continue;
                }
                const auto found = node.parameter.find(name);
                if (found == node.parameter.end()) {
                    return;
                }
                if (const auto* number = std::get_if<float>(&found->second)) {
                    value = *number;
                    success = true;
                } else if (const auto* number = std::get_if<int32_t>(&found->second)) {
                    value = static_cast<float>(*number);
                    success = true;
                }
                return;
            }
        });
        return success;
    }

    uint64_t findNodeByFilterId(const std::string& filterId) const override {
        uint64_t result = 0;
        render_.postSync([this, filterId, &result] {
            for (const auto& node : graphDocument_.nodes()) {
                if (node.filterId == filterId) {
                    result = node.id;
                    return;
                }
            }
        });
        return result;
    }

    void shutdown() override {
        if (shutdownDone_) {
            return;
        }
        shutdownDone_ = true;

        {
            std::lock_guard lock(events_->lifetime);
            events_->alive.store(false, std::memory_order_release);
            deviceEvents_.reset();
        }
        events_->listener.store(nullptr, std::memory_order_release);
        if (playback_) {
            playback_->shutdown();
        }
        render_.postSync([this] {
            detachWindowOnRenderThread();
            graphDocument_ = {};
            lastRendered_ = {};
            renderEngine_.reset();
            lastPacket_.reset();
        });
        render_.stop();
        LOG_INFO("IPreviewer: GPU resources released");
    }

    State state() const override {
        return playback_ ? playback_->snapshot().state : State::Idle;
    }

    bool isPlaying() const override {
        return playback_ && playback_->snapshot().state == State::Playing;
    }

    double currentTime() const override {
        return playback_ ? playback_->snapshot().currentTime : 0.0;
    }

    double duration() const override {
        return playback_ ? playback_->snapshot().duration : 0.0;
    }

    bool isSeekable() const override {
        return playback_ && playback_->snapshot().seekable;
    }

    double fps() const override {
        return playback_ ? playback_->snapshot().fps : 0.0;
    }

    int64_t frameCount() const override {
        return playback_ ? playback_->snapshot().frameCount : 0;
    }

    std::string effectGraphPath() const override {
        std::string result;
        render_.postSync([this, &result] { result = effectGraphPath_; });
        return result;
    }

    effects::EffectGraph effectGraphSnapshot() const override {
        effects::EffectGraph snapshot;
        render_.postSync([this, &snapshot] { snapshot = graphDocument_; });
        return snapshot;
    }

    bool previewClipEffects(std::string clipId, std::optional<JsonValue> effects) override {
        if (!playback_ || shutdownDone_) {
            return false;
        }
        const auto snapshot = playback_->snapshot();
        if (snapshot.state != State::Paused && snapshot.state != State::Loading) {
            return false;
        }
        {
            std::lock_guard lock(effectsMutex_);
            pendingEffects_ = EffectsUpdate{snapshot.generation, std::move(clipId), std::move(effects)};
            if (effectsQueued_) {
                return true;
            }
            effectsQueued_ = true;
        }
        render_.post([this] {
            if (applyPendingEffects(true)) {
                renderPacket();
            }
        });
        return true;
    }

  private:
    struct EffectsUpdate {
        uint64_t generation;
        std::string clipId;
        std::optional<JsonValue> effects;
    };

    // Only the render worker touches the cached packet. A seek may still be
    // decoding its first frame; leave the edit for that frame in this case.
    bool applyPendingEffects(bool fromCommand) {
        std::optional<EffectsUpdate> update;
        {
            std::lock_guard lock(effectsMutex_);
            if (fromCommand) {
                effectsQueued_ = false;
            }
            if (!pendingEffects_) {
                return false;
            }
            if (!playback_->isCurrentGeneration(pendingEffects_->generation)) {
                pendingEffects_.reset();
                return false;
            }
            if (!lastPacket_ || lastPacket_->generation != pendingEffects_->generation) {
                return false;
            }
            update = std::exchange(pendingEffects_, std::nullopt);
        }
        if (lastPacket_->sourceMode || !lastPacket_->plan) {
            return false;
        }
        auto plan = CompositionBuilder::withClipEffects(
            *lastPacket_->plan, update->clipId, std::move(update->effects)
        );
        if (!plan) {
            return false;
        }
        lastPacket_->plan = std::move(plan);
        return true;
    }

    struct Events {
        std::mutex lifetime, mutex;
        TaskDispatcher dispatcher;
        std::atomic<Listener*> listener{nullptr};
        std::atomic<bool> alive{true}, waitingForDevice{false};
        std::atomic<uint64_t> generation{0};
    };

    template <class F> void notifyListener(F callback, uint64_t generation = 0) {
        auto events = events_;
        TaskDispatcher dispatcher;
        {
            std::lock_guard lock(events->mutex);
            dispatcher = events->dispatcher;
        }
        auto task = [events, generation, callback = std::move(callback)] {
            if (!events->alive.load(std::memory_order_acquire) ||
                (generation != 0 && events->generation.load(std::memory_order_acquire) != generation)) {
                return;
            }
            if (auto* listener = events->listener.load(std::memory_order_acquire)) {
                callback(*listener);
            }
        };
        if (dispatcher) {
            dispatcher(std::move(task));
        } else {
            task();
        }
    }

    template <class F> void forwardListener(F callback) {
        if (!events_->alive.load(std::memory_order_acquire)) {
            return;
        }
        if (auto* listener = events_->listener.load(std::memory_order_acquire)) {
            callback(*listener);
        }
    }

    void bindPlayback() {
        const auto events = events_;
        playback_->setTaskDispatcher([events](Task task) {
            TaskDispatcher dispatcher;
            {
                std::lock_guard lock(events->mutex);
                dispatcher = events->dispatcher;
            }
            auto guarded = [events, task = std::move(task)] {
                if (events->alive.load(std::memory_order_acquire)) {
                    task();
                }
            };
            if (dispatcher) {
                dispatcher(std::move(guarded));
            } else {
                guarded();
            }
        });
        playback_->onStateChanged = [this](State state) {
            forwardListener([state](Listener& listener) { listener.onStateChanged(state); });
        };
        playback_->onWakeRender = [this] { render_.setPlaying(true); };
        playback_->onFrameDecoded = [this](DecodedFrame packet) {
            if (!playback_->isCurrentFrame(packet)) {
                return;
            }
            lastPacket_ = std::move(packet);
            applyPendingEffects(false);
            renderPacket();
        };
        playback_->onPositionChanged = [this](double seconds) {
            forwardListener([seconds](Listener& listener) { listener.onPositionChanged(seconds); });
        };
        playback_->onDurationChanged = [this](double seconds) {
            forwardListener([seconds](Listener& listener) { listener.onDurationChanged(seconds); });
        };
        playback_->onEndOfStream = [this] {
            forwardListener([](Listener& listener) { listener.onEndOfStream(); });
        };
        playback_->onOpenFailed = [this](const std::string& reason) {
            forwardListener([reason](Listener& listener) { listener.onOpenFailed(reason); });
        };
    }

    struct DiagnosticInputs {
        ColorSettings color;
        std::map<std::string, std::string> sources;
        bool operator==(const DiagnosticInputs&) const = default;
    };

    void resetPresentation(std::optional<DiagnosticInputs> inputs = std::nullopt) {
        const uint64_t generation = playback_->snapshot().generation;
        events_->generation.store(generation, std::memory_order_release);
        render_.post([this, generation, inputs = std::move(inputs)]() mutable {
            if (!playback_->isCurrentGeneration(generation)) {
                return;
            }
            if (!inputs || inputs != diagnosticInputs_) {
                reportedDiagnostics_.clear();
                diagnosticInputs_ = std::move(inputs);
            }
            lastRendered_ = {};
            if (lastPacket_ && lastPacket_->generation != generation) {
                lastPacket_.reset();
            }
            if (lastPacket_) {
                renderPacket();
            }
        });
        render_.setPlaying(true);
    }

    struct PlaybackTiming {
        uint64_t count = 0;
        double sumMs = 0.0;
        double maxMs = 0.0;
        int64_t worstTargetFrame = 0;

        void add(double ms, int64_t targetFrame) {
            if (ms < 0.0) {
                return; // This stage was not reached.
            }
            if (count == 0 || ms > maxMs) {
                maxMs = ms;
                worstTargetFrame = targetFrame;
            }
            ++count;
            sumMs += ms;
        }

        double averageMs() const {
            return count ? sumMs / count : 0.0;
        }
    };

    struct PlaybackStats {
        Clock::time_point lastSummary{};
        PlaybackTiming render, output, present, total;
        uint64_t fallbacks = 0;
        uint64_t failures = 0;
    };

    void recordPlaybackTiming(
        const DecodedFrame& packet,
        double renderMs,
        double outputMs,
        double presentMs,
        double totalMs,
        bool fallback,
        bool presented
    ) {
        // Render-thread-only, retaining each clip's throttle when switching back.
        if (playbackStatsGeneration_ != packet.generation) {
            playbackStats_.clear();
            playbackStatsGeneration_ = packet.generation;
        }
        auto& stats = playbackStats_[packet.clipId];
        stats.render.add(renderMs, packet.targetPosition);
        stats.output.add(outputMs, packet.targetPosition);
        stats.present.add(presentMs, packet.targetPosition);
        stats.total.add(totalMs, packet.targetPosition);
        stats.fallbacks += fallback ? 1 : 0;
        stats.failures += presented ? 0 : 1;
        const auto now = Clock::now();
        if (stats.lastSummary != Clock::time_point{} && now - stats.lastSummary < std::chrono::seconds(1)) {
            return;
        }

        const auto extent = lastRendered_.extent(); // Metadata only; no GPU readback.
        const auto source = packet.source           ? packet.source
                            : packet.layers.empty() ? std::shared_ptr<VideoFrame>{}
                                                    : packet.layers.front().frame;
        LOG_INFO(
            "[PlaybackDiag] render summary generation={} clipId='{}' mediaRef='{}' sourceMode={} "
            "source={}x{} output={}x{} surface={}x{} target_frame={} count={} fallbacks={} failures={} "
            "timings=API_wall_ms_not_GPU_timestamps "
            "render_ms_wall(count/avg/max/worst_target_frame)={}/{:.3f}/{:.3f}/{} "
            "output_ms_wall(count/avg/max/worst_target_frame)={}/{:.3f}/{:.3f}/{} "
            "present_ms_wall(count/avg/max/worst_target_frame)={}/{:.3f}/{:.3f}/{} "
            "total_ms_wall(count/avg/max/worst_target_frame)={}/{:.3f}/{:.3f}/{}",
            packet.generation, packet.clipId, packet.mediaRef, packet.sourceMode,
            source ? source->spec().width : 0, source ? source->spec().height : 0, extent.width,
            extent.height, videoWidth_, videoHeight_, packet.targetPosition, stats.total.count,
            stats.fallbacks, stats.failures, stats.render.count, stats.render.averageMs(), stats.render.maxMs,
            stats.render.worstTargetFrame, stats.output.count, stats.output.averageMs(), stats.output.maxMs,
            stats.output.worstTargetFrame, stats.present.count, stats.present.averageMs(),
            stats.present.maxMs, stats.present.worstTargetFrame, stats.total.count, stats.total.averageMs(),
            stats.total.maxMs, stats.total.worstTargetFrame
        );
        Logger::ModuleLogger(__FILE__)->flush();
        stats = {};
        stats.lastSummary = Clock::now();
    }

    void renderPacket() {
        if (!lastPacket_ || !renderEngine_ || !videoOutput_->hasSurface() ||
            !playback_->isCurrentFrame(*lastPacket_)) {
            return;
        }
        const auto totalStart = Clock::now();
        const auto& packet = *lastPacket_;
        const bool projectSourceColor =
            packet.sourceMode && sourceColorGeneration_ != 0 && packet.generation >= sourceColorGeneration_;
        CompositionPlan sourcePlan;
        if (projectSourceColor) {
            if (packet.plan) {
                sourcePlan = *packet.plan;
            }
            sourcePlan.settings = packet.settings;
            sourcePlan.colorSettings = sourceColorSettings_;
        }
        renderer::RenderRequest request;
        request.plan = projectSourceColor ? &sourcePlan : packet.plan.get();
        request.source = packet.source;
        if (!projectSourceColor) {
            request.immutablePlan = packet.plan;
        }
        request.layers = packet.layers;
        if (projectSourceColor) {
            const auto overrideSpace = sourceColorSettings_.inputColorSpaces.find(sourceMediaRef_);
            if (overrideSpace != sourceColorSettings_.inputColorSpaces.end()) {
                request.inputColorSpace = overrideSpace->second;
            }
        }
        request.sourceId = projectSourceColor ? sourceMediaRef_ : packet.mediaRef;
        request.settings = packet.settings;
        request.targetFrame = packet.targetPosition;
        request.clipId = packet.clipId;
        request.clipLocalFrame = packet.clipLocalFrame;
        request.sourceMode = packet.sourceMode;
        request.previewDivisor = previewDivisor_;
        request.blank = packet.blank;
        std::vector<std::string> diagnostics;
        request.diagnostics = &diagnostics;
        std::string error;
        renderer::RenderRequest::PreviewStatus preview;
        request.preview = &preview;
        renderer::ColorOutputRequest output;
        if (request.plan) {
            output = renderer::color::videoOutput(request.plan->colorSettings, true);
        } else {
            output.intent = renderer::ColorOutputIntent::CodePreserving;
        }
        auto renderStart = Clock::now();
        auto rendered = renderEngine_->renderOutput(request, output, &error);
        if (!playback_->isCurrentFrame(packet)) {
            return;
        }
        double renderMs = elapsedMs(renderStart);
        if (!rendered && preview.resourceBusy && lastRendered_) {
            recordPlaybackTiming(packet, renderMs, -1.0, -1.0, elapsedMs(totalStart), false, false);
            return;
        }
        lastRendered_ = std::move(rendered);
        bool fallback = false;
        CompositionPlan fallbackPlan;
        if (!lastRendered_) {
            LOG_ERROR("IPreviewer: composition render failed: {}", error);
            notifyListener(
                [error](Listener& listener) { listener.onRenderFailed(error); }, packet.generation
            );
            // Do not leave a stale successful frame visible after a failed request.
            request.blank = true;
            request.source.reset();
            request.layers.clear();
            if (request.plan) {
                fallbackPlan.settings = request.plan->settings;
                fallbackPlan.colorSettings = request.plan->colorSettings;
                request.plan = &fallbackPlan;
                request.immutablePlan.reset();
            }
            fallback = true;
            renderStart = Clock::now();
            lastRendered_ = renderEngine_->renderOutput(request, output, &error);
            renderMs += elapsedMs(renderStart);
        }
        // The output transform is part of renderMs, with no separate GPU submission.
        constexpr double outputMs = -1.0;
        if (!lastRendered_) {
            LOG_ERROR("IPreviewer: blank fallback render failed: {}", error);
            recordPlaybackTiming(packet, renderMs, outputMs, -1.0, elapsedMs(totalStart), fallback, false);
            return;
        }
        std::string diagnosticSource = projectSourceColor ? sourceMediaRef_ : packet.mediaRef;
        if (diagnosticSource.empty() && request.plan) {
            for (const auto& track : request.plan->tracks) {
                for (const auto& clip : track.clips) {
                    if (packet.sourceMode || clip.id == packet.clipId) {
                        diagnosticSource = clip.sourcePath;
                        break;
                    }
                }
                if (!diagnosticSource.empty()) {
                    break;
                }
            }
            if (diagnosticSource.empty() && !packet.layers.empty()) {
                diagnosticSource = packet.layers.front().trackId + ":" + packet.layers.front().clipId;
            }
        }
        for (const auto& diagnostic : diagnostics) {
            if (!reportedDiagnostics_.emplace(diagnosticSource, diagnostic).second) {
                continue;
            }
            LOG_WARN("IPreviewer: {}", diagnostic);
            notifyListener(
                [diagnostic](Listener& listener) { listener.onRenderDiagnostic(diagnostic); },
                packet.generation
            );
        }
        // Rendering may have overlapped a plan refresh or another scrub.
        if (!playback_->isCurrentFrame(packet)) {
            return;
        }
        const auto presentStart = Clock::now();
        const bool presented = videoOutput_->present(lastRendered_);
        reportMonitor();
        const double presentMs = elapsedMs(presentStart);
        recordPlaybackTiming(
            packet, renderMs, outputMs, presentMs, elapsedMs(totalStart), fallback, presented
        );
        notifyPresented(packet, presented);
    }

    bool loadEffectGraph(const std::string& path, std::string* error) {
        if (path.empty()) {
            if (error) {
                *error = "Effect graph path is empty";
            }
            return false;
        }
        if (!renderEngine_ || !videoOutput_->hasSurface()) {
            if (error) {
                *error = "GPU previewer is not initialized";
            }
            return false;
        }

        effects::EffectGraph graphDocument;
        if (!graphDocument.loadFromJsonFile(path, error)) {
            return false;
        }
        if (!renderEngine_->setEffectGraphSnapshot(graphDocument, error)) {
            return false;
        }
        graphDocument_ = std::move(graphDocument);
        effectGraphPath_ = path;
        notifyListener([path](Listener& listener) { listener.onEffectGraphChanged(path); });
        presentCurrentFrame();
        return true;
    }

    void presentCurrentFrame() {
        renderPacket();
    }

    const effects::EffectNodeDesc* findDocumentNode(uint64_t nodeId) const {
        for (const auto& node : graphDocument_.nodes()) {
            if (node.id == nodeId) {
                return &node;
            }
        }
        return nullptr;
    }

    void retrySurface(void* surface, int width, int height) {
        attachWindowOnRenderThread(surface, width, height);
        if (surface_ || !events_->alive) {
            return;
        }
        if (--attemptsLeft_ > 0 && !renderEngine_) {
            surface_ = surface;
            videoWidth_ = width;
            videoHeight_ = height;
            events_->waitingForDevice = true;
        }
        notifyListener([](Listener& l) { l.onRenderFailed("Render device unavailable"); });
    }

    void attachWindowOnRenderThread(void* nativeSurface, int width, int height) {
        if (!playback_) {
            return;
        }
        detachWindowOnRenderThread();

        std::string error;
        if (!renderEngine_) {
            auto engine = std::make_unique<renderer::RenderEngine>();
            if (!engine->initialize(&error) || (!graphDocument_.nodes().empty() &&
                                                !engine->setEffectGraphSnapshot(graphDocument_, &error))) {
                LOG_ERROR("IPreviewer: render engine initialization failed: {}", error);
                return;
            }
            renderEngine_ = std::move(engine);
            renderKey_ = renderEngine_->deviceKey();
            try {
                renderEngine_->prepareColorWheels([this, key = renderKey_](Task task) {
                    render_.post([this, key, task = std::move(task)] {
                        if (renderEngine_ && renderKey_ == key && !isPlaying()) {
                            task();
                        }
                    });
                });
            } catch (const std::exception& e) {
                LOG_WARN("IPreviewer: deferred color wheel preparation: {}", e.what());
            }
        }
        if (!videoOutput_->attachSurface(nativeSurface, width, height, renderKey_, &error)) {
            LOG_ERROR("IPreviewer: surface initialization failed: {}", error);
            return;
        }
        surface_ = nativeSurface;
        videoWidth_ = width;
        videoHeight_ = height;
        renderPacket();
        LOG_INFO(
            "IPreviewer: attached native surface 0x{:x} {}x{}", reinterpret_cast<uintptr_t>(nativeSurface),
            width, height
        );
    }

    void detachWindowOnRenderThread() {
        events_->waitingForDevice = false;
        surface_ = nullptr;
        videoOutput_->detachSurface();
        lastRendered_ = {};
        videoWidth_ = 0;
        videoHeight_ = 0;
    }

    mutable MultithreadedRendering::RenderThread render_;
    std::shared_ptr<Events> events_ = std::make_shared<Events>();
    std::unique_ptr<VideoEngine> playback_;
    std::unique_ptr<renderer::RenderEngine> renderEngine_;
    std::unique_ptr<output::IVideoOutput> videoOutput_ = output::OutputSystem::createVideoOutput();
    resource::Subscription deviceEvents_;
    resource::DeviceKey renderKey_;
    void* surface_ = nullptr;
    int attemptsLeft_ = 0;
    std::optional<DecodedFrame> lastPacket_;
    // At most one render in progress and one replaceable edit waiting.
    std::mutex effectsMutex_;
    std::optional<EffectsUpdate> pendingEffects_;
    bool effectsQueued_ = false;
    effects::EffectGraph graphDocument_;
    renderer::RenderedFrame lastRendered_;
    std::string monitorStatus_;
    std::optional<DiagnosticInputs> diagnosticInputs_;
    std::set<std::pair<std::string, std::string>> reportedDiagnostics_;
    std::map<std::string, PlaybackStats> playbackStats_;
    uint64_t playbackStatsGeneration_ = 0;
    ColorSettings sourceColorSettings_;
    std::string sourceMediaRef_;
    uint64_t sourceColorGeneration_ = 0;
    std::string effectGraphPath_;
    unsigned previewDivisor_ = 1;
    int videoWidth_ = 0;
    int videoHeight_ = 0;
    bool shutdownDone_ = false;
};

} // namespace

void IPreviewer::initLoader() {
    renderer::prepareGraphicsLoader();
}

std::unique_ptr<IPreviewer> IPreviewer::create() {
    return std::make_unique<Previewer>();
}

} // namespace heisenberg
