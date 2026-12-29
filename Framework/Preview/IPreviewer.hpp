#pragma once

#include <Preview/VideoEngine.hpp>
#include <Output/Video/Monitor.hpp>
#include <Composition/EffectGraph/EffectGraph.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace heisenberg {

struct Timeline;
class MediaManifest;

class IPreviewer {
  public:
    using State = VideoEngine::State;
    using Task = VideoEngine::Task;
    using TaskDispatcher = VideoEngine::TaskDispatcher;

    class Listener {
      public:
        virtual ~Listener() = default;

        virtual void onStateChanged(State /*state*/) {}

        virtual void onPositionChanged(double /*seconds*/) {}

        virtual void onFramePresented(double /*seconds*/) {}

        virtual void onDurationChanged(double /*seconds*/) {}

        virtual void onEndOfStream() {}

        virtual void onOpenFailed(const std::string& /*reason*/) {}

        virtual void onEffectGraphChanged(const std::string& /*path*/) {}

        virtual void onEffectGraphFailed(const std::string& /*message*/) {}

        // Diagnostics describe a usable frame, e.g. an assumed input color space.
        virtual void onRenderDiagnostic(const std::string& /*message*/) {}

        virtual void onMonitorChanged(const std::string&) {}

        virtual void onRenderFailed(const std::string& /*message*/) {}
    };

    static void initLoader();
    static std::unique_ptr<IPreviewer> create();

    virtual ~IPreviewer() = default;

    virtual void setTaskDispatcher(TaskDispatcher dispatcher) = 0;
    virtual void setListener(Listener* listener) = 0;

    virtual void attachWindow(void* nativeSurface, int w, int h) = 0;
    virtual void detachWindow() = 0;

    virtual void refreshMonitor(output::MonitorMode) {}
    virtual void setPreviewDivisor(unsigned) {}

    virtual void resize(int w, int h) = 0;
    virtual void open(const std::string& path) = 0;
    virtual void
    openSource(const std::string& path, const ColorSettings& colorSettings, const std::string& mediaRef) = 0;
    // Reinterpret a retained source frame without reopening the decoder or seeking.
    virtual void updateSourceColorSettings(const ColorSettings&) {}
    virtual void openPlaylist(const std::string& path) = 0;
    virtual void
    openTimeline(const Timeline& timeline, const MediaManifest& manifest, const std::string& projectDir) = 0;
    // The first presented frame belongs to the requested timeline position.
    virtual void openComposition(const CompositionPlan& plan, int64_t initialFrame = 0) = 0;
    virtual void close() = 0;
    virtual void play() = 0;
    virtual void pause() = 0;
    virtual void togglePlayPause() = 0;
    virtual void seek(double seconds) = 0;
    virtual void beginScrub() = 0;
    virtual void scrubToFrame(int64_t frameIndex) = 0;
    virtual void endScrub(int64_t frameIndex) = 0;
    virtual void stepForward(int frames = 1) = 0;
    virtual void stepBackward(int frames = 1) = 0;
    virtual void goToStart() = 0;
    virtual void goToEnd() = 0;
    virtual void setHardwareDecode(bool enabled) = 0;
    virtual void openEffectGraph(const std::string& path) = 0;
    virtual bool setNodeParameter(uint64_t nodeId, const std::string& name, float value) = 0;
    virtual bool setFilterParameter(const std::string& filterId, const std::string& name, float value) = 0;
    virtual bool
    getFilterParameter(const std::string& filterId, const std::string& name, float& value) const = 0;
    virtual uint64_t findNodeByFilterId(const std::string& filterId) const = 0;
    virtual void shutdown() = 0;

    virtual State state() const = 0;
    virtual bool isPlaying() const = 0;
    virtual double currentTime() const = 0;
    virtual double duration() const = 0;
    virtual bool isSeekable() const = 0;
    virtual double fps() const = 0;
    virtual int64_t frameCount() const = 0;
    virtual std::string effectGraphPath() const = 0;
    virtual effects::EffectGraph effectGraphSnapshot() const = 0;
    // Transient edit on a stationary timeline. Commit/cancel opens the authoritative plan.
    virtual bool previewClipEffects(std::string clipId, std::optional<JsonValue> effects) = 0;
};

} // namespace heisenberg
