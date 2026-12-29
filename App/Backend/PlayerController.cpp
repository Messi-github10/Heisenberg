#include "PlayerController.hpp"
#include "EditorSession.hpp"

#include <Composition/CompositionBuilder.hpp>
#include <MainWidget/VideoWidget.hpp>
#include <Utiles/Logger/Logger.hpp>

#include <QMetaObject>
#include <QTimer>

#include <utility>
#include <algorithm>
#include <cmath>

namespace heisenberg {
namespace ui {

PlayerController::PlayerController(EditorSession* session, QObject* parent)
    : QObject(parent)
    , previewer_(heisenberg::IPreviewer::create())
    , previewerAlive_(std::make_shared<std::atomic<bool>>(true))
    , session_(session) {
    previewer_->setTaskDispatcher(
        [this, alive = previewerAlive_](heisenberg::IPreviewer::Task task) {
            QMetaObject::invokeMethod(this, [alive, task = std::move(task)]() mutable {
                if (!alive->load() || !task) return;
                task();
            }, Qt::QueuedConnection);
        });
    previewer_->setListener(this);
    connect(session_, &EditorSession::projectChanged, this, [this]() {
        timelineTime_ = 0.0;
        previewingSource_ = false;
        sourceReady_ = false;
        currentSourceMediaRef_.clear();
        emit sourceMarkingChanged();
    });
    connect(session_, &EditorSession::sourceRangeChanged, this, [this](const QString& ref) {
        if (ref == currentSourceMediaRef_) emit sourceMarkingChanged();
    });
    connect(session_, &EditorSession::timelineChanged, this, [this](qint64 focusFrame) {
        // Keep the asset, playhead and marks on color edits, including undo and redo.
        const auto& colors = session_->editor().project().colorSettings;
        if (previewingSource_ && previewer_ && focusFrame < 0 && colors != sourceColors_) {
            sourceColors_ = colors;
            previewer_->updateSourceColorSettings(colors);
            return;
        }
        showTimeline(focusFrame);
    });
    connect(session_, &EditorSession::clipEffectsPreviewChanged, this, [this](const QString& id) {
        if (!previewer_) return;
        const auto* timeline = session_->editor().activeTimeline();
        const auto* clip = timeline ? timeline->clipById(id.toStdString()) : nullptr;
        if (!clip) return;
        if (!previewingSource_ && previewer_->previewClipEffects(clip->id, clip->effects)) return;
        showTimeline();
    });
}

PlayerController::~PlayerController() {
    shutdown();
}

void PlayerController::shutdown() {
    if (shutdownDone_) return;
    shutdownDone_ = true;
    sourceReady_ = false;
    currentSourceMediaRef_.clear();
    emit sourceMarkingChanged();

    if (previewerAlive_) previewerAlive_->store(false);
    if (previewer_) {
        previewer_->setListener(nullptr);
        previewer_->shutdown();
        previewer_.reset();
    }

    LOG_INFO("PlayerController: GPU resources released");
}

void PlayerController::bindVideoOutput(VideoWidget* widget) {
    if (!widget || !previewer_) return;
    videoOutput_ = widget;

    const int width = widget->width() > 0 ? widget->width() : 640;
    const int height = widget->height() > 0 ? widget->height() : 360;
    previewer_->attachWindow(widget->nativeWindow(), width, height);

    auto* monitorTimer = new QTimer(widget);
    auto mode = std::make_shared<output::MonitorMode>(output::MonitorMode::Auto);
    connect(widget, &VideoWidget::previewDivisorChanged, this, [this](unsigned divisor) {
        if (previewer_) previewer_->setPreviewDivisor(divisor);
    });
    connect(widget, &VideoWidget::monitorModeChanged, this, [this,mode](int index) {
        *mode = static_cast<output::MonitorMode>(index);
        if (previewer_) previewer_->refreshMonitor(*mode);
    });
    connect(monitorTimer, &QTimer::timeout, this, [this,mode] {
        if (previewer_) previewer_->refreshMonitor(*mode);
    });
    connect(widget, &VideoWidget::monitorProbeRequested, this, [this,mode] {
        if (previewer_) previewer_->refreshMonitor(*mode);
    });
    monitorTimer->start(1000);
    connect(widget, &QObject::destroyed, this, [this,widget] {
        if (videoOutput_ == widget) videoOutput_ = nullptr;
    });
    connect(widget, &VideoWidget::windowResized, this, [this](int w, int h) {
        if (previewer_) previewer_->resize(w, h);
    });
}

void PlayerController::setHardwareDecode(bool enabled) {
    if (previewer_) previewer_->setHardwareDecode(enabled);
}

std::optional<effects::EffectGraph> PlayerController::effectGraphSnapshot() const {
    if (!previewer_) return std::nullopt;
    auto graph = previewer_->effectGraphSnapshot();
    if (graph.nodes().empty() && graph.edges().empty()) return std::nullopt;
    return graph;
}

void PlayerController::openEffectGraph(const QString& path) {
    if (previewer_) previewer_->openEffectGraph(path.toStdString());
}

bool PlayerController::setFilterParameter(const QString& filterId,
                                          const QString& name,
                                          float value) {
    return previewer_
        && previewer_->setFilterParameter(filterId.toStdString(),
                                          name.toStdString(), value);
}

bool PlayerController::getFilterParameter(const QString& filterId,
                                          const QString& name,
                                          float& value) const {
    return previewer_
        && previewer_->getFilterParameter(filterId.toStdString(),
                                          name.toStdString(), value);
}

bool PlayerController::openFile(const QString& path) {
    return openSource(path);
}

bool PlayerController::openSource(const QString& path, const std::string& mediaRef) {
    if (!previewer_) return false;
    pendingPosition_ = -1.0;
    scrubRequested_ = false;
    pendingScrubFrame_ = -1;
    previewingSource_ = true;
    sourceReady_ = false;
    currentSourceMediaRef_ = QString::fromUtf8(mediaRef.c_str());
    currentFile_ = path;
    currentTime_ = 0.0;
    duration_ = 0.0;
    frameCount_ = 0;
    isSeekable_ = false;
    isPlaying_ = false;
    emit previewModeChanged(true, path);
    emit currentTimeChanged();
    emit durationChanged();
    emit frameCountChanged();
    emit isSeekableChanged();
    emit isPlayingChanged();
    emit sourceMarkingChanged();
    emit currentFileChanged();
    sourceColors_ = session_->editor().project().colorSettings;
    previewer_->openSource(path.toUtf8().toStdString(), sourceColors_, mediaRef);
    return true;
}

bool PlayerController::openPlaylist(const QString& path) {
    QString error;
    if (session_->loadPackage(path, &error)) return true;
    closeFile();
    emit playbackFailed(error);
    return false;
}

void PlayerController::previewAsset(const QString& mediaRef) {
    const auto asset = session_->editor().resolver().asset(mediaRef.toStdString());
    if (asset.missing) { closeFile(); emit playbackFailed(tr("This media is offline.")); return; }
    openSource(QString::fromUtf8(asset.path.c_str()), mediaRef.toUtf8().toStdString());
}

void PlayerController::showTimeline(qint64 focusFrame) {
    if (!previewer_) return;
    const auto snapshot = session_->snapshot();
    const auto* timeline = snapshot.activeTimeline();
    previewingSource_ = false;
    sourceReady_ = false;
    currentSourceMediaRef_.clear();
    emit sourceMarkingChanged();
    emit previewModeChanged(false, timeline ? QString::fromUtf8(timeline->name.c_str()) : tr("Timeline"));
    scrubRequested_ = false;
    pendingScrubFrame_ = -1;
    // A grade drag can replace the plan again before the first paused callback.
    // Open directly at the playhead so a frame from time zero can never flash.
    pendingPosition_ = -1.0;
    frameCount_ = timeline ? timeline->totalFrames() : 0;
    duration_ = timeline ? static_cast<double>(frameCount_) / timeline->fps : 0.0;
    qint64 initialFrame = 0;
    if (timeline && frameCount_ > 0) {
        const auto requested = focusFrame >= 0 ? focusFrame : std::llround(timelineTime_ * timeline->fps);
        initialFrame = std::clamp<qint64>(requested, 0, frameCount_ - 1);
        timelineTime_ = static_cast<double>(initialFrame) / timeline->fps;
    } else {
        timelineTime_ = 0.0;
    }
    currentTime_ = timelineTime_;
    emit durationChanged();
    emit frameCountChanged();
    emit currentTimeChanged();
    if (!timeline || frameCount_ == 0) {
        closeFile();
        return;
    }
    CompositionPlan plan;
    std::string error;
    if (!CompositionBuilder::build(snapshot, plan, &error)) {
        emit playbackFailed(QString::fromUtf8(error.c_str()));
        return;
    }
    previewer_->openComposition(plan, initialFrame);
}

void PlayerController::closeFile() {
    const bool wasSource = previewingSource_;
    previewingSource_ = false;
    sourceReady_ = false;
    currentSourceMediaRef_.clear();
    pendingPosition_ = -1.0;
    scrubRequested_ = false;
    pendingScrubFrame_ = -1;
    if (previewer_) previewer_->close();
    currentFile_.clear();
    currentTime_ = 0.0;
    duration_    = 0.0;
    frameCount_  = 0;
    isSeekable_  = false;
    isPlaying_   = false;
    emit currentFileChanged();
    emit currentTimeChanged();
    emit durationChanged();
    emit frameCountChanged();
    emit isSeekableChanged();
    emit isPlayingChanged();
    if (wasSource) emit previewModeChanged(false, tr("Timeline"));
    emit sourceMarkingChanged();
}

bool PlayerController::sourceMarkingAvailable() const {
    if (!previewer_ || !sourceReady_ || !previewingSource_ || currentSourceMediaRef_.isEmpty()) return false;
    const auto state = previewer_->state();
    if (state == IPreviewer::State::Idle || state == IPreviewer::State::Loading) return false;
    const auto* media = session_->editor().manifest().find(currentSourceMediaRef_.toUtf8().toStdString());
    return media && std::isfinite(media->duration) && media->duration > 0.0 &&
        std::isfinite(previewer_->fps()) && previewer_->fps() > 0.0 && previewer_->frameCount() > 0 &&
        std::isfinite(previewer_->currentTime());
}

void PlayerController::markSourceIn() {
    if (!sourceMarkingAvailable()) return;
    const double fps = previewer_->fps();
    const double frame = std::clamp(std::round(previewer_->currentTime() * fps),
                                    0.0, static_cast<double>(previewer_->frameCount() - 1));
    const auto* media = session_->editor().manifest().find(currentSourceMediaRef_.toUtf8().toStdString());
    if (!session_->setSourceIn(currentSourceMediaRef_, std::min(frame / fps, media->duration)))
        emit playbackFailed(tr("Source In must be before Out. Clear the range to start a new selection."));
}

void PlayerController::markSourceOut() {
    if (!sourceMarkingAvailable()) return;
    const double fps = previewer_->fps();
    const double frame = std::clamp(std::round(previewer_->currentTime() * fps),
                                    0.0, static_cast<double>(previewer_->frameCount() - 1));
    const auto* media = session_->editor().manifest().find(currentSourceMediaRef_.toUtf8().toStdString());
    if (!session_->setSourceOut(currentSourceMediaRef_, std::min((frame + 1.0) / fps, media->duration)))
        emit playbackFailed(tr("Source Out must follow In. Clear the range to start a new selection."));
}

void PlayerController::clearSourceRange() {
    if (sourceMarkingAvailable()) session_->clearSourceRange(currentSourceMediaRef_);
}

void PlayerController::play() {
    if (previewer_) previewer_->play();
}
void PlayerController::pause() {
    if (previewer_) previewer_->pause();
}
void PlayerController::togglePlayPause() {
    if (previewer_) previewer_->togglePlayPause();
}
void PlayerController::seek(double seconds) {
    if (!previewer_) return;
    // An explicit seek can arrive while the current request is still loading.
    if (previewer_->state() == IPreviewer::State::Loading) {
        pendingPosition_ = seconds;
        return;
    }
    pendingPosition_ = -1.0;
    previewer_->seek(seconds);
}
void PlayerController::seekTimelineFrame(qint64 frame) {
    const auto* timeline = session_->editor().activeTimeline();
    if (!previewer_ || !timeline || timeline->totalFrames() <= 0) return;
    frame = std::clamp<qint64>(frame, 0, timeline->totalFrames() - 1);
    const double seconds = static_cast<double>(frame) / timeline->fps;
    if (previewingSource_ || previewer_->state() == IPreviewer::State::Idle) {
        showTimeline(frame);
        return;
    }
    // An inspector edit may reopen the composition before the seek callback arrives.
    timelineTime_ = seconds;
    pause();
    seek(seconds);
}

void PlayerController::beginScrub() {
    if (!previewer_) return;
    if (previewingSource_) showTimeline();
    scrubRequested_ = true;
    if (previewer_->state() != IPreviewer::State::Loading) previewer_->beginScrub();
}
void PlayerController::scrubToFrame(qint64 frame) {
    if (!previewer_) return;
    pendingScrubFrame_ = frame;
    if (previewer_->state() == IPreviewer::State::Loading) return;
    previewer_->scrubToFrame(frame);
}
void PlayerController::endScrub(qint64 frame) {
    scrubRequested_ = false;
    pendingScrubFrame_ = -1;
    if (!previewer_) return;
    const auto* timeline = session_->editor().activeTimeline();
    if (timeline) timelineTime_ = static_cast<double>(frame) / timeline->fps;
    if (previewer_->state() == IPreviewer::State::Loading) {
        if (timeline) pendingPosition_ = timelineTime_;
        return;
    }
    previewer_->endScrub(frame);
}
void PlayerController::stepForward(int n) {
    if (previewer_) previewer_->stepForward(n);
}
void PlayerController::stepBackward(int n) {
    if (previewer_) previewer_->stepBackward(n);
}
void PlayerController::goToStart() {
    if (previewer_) previewer_->goToStart();
}
void PlayerController::goToEnd() {
    if (previewer_) previewer_->goToEnd();
}

void PlayerController::onStateChanged(heisenberg::IPreviewer::State state) {
    const bool playing = (state == heisenberg::IPreviewer::State::Playing);
    if (isPlaying_ != playing) {
        isPlaying_ = playing;
        emit isPlayingChanged();
    }
    if (!previewer_) return;
    sourceReady_ = previewingSource_ && state != IPreviewer::State::Idle && state != IPreviewer::State::Loading;
    emit sourceMarkingChanged();
    const bool seekable = previewer_->isSeekable();
    if (isSeekable_ != seekable) {
        isSeekable_ = seekable;
        emit isSeekableChanged();
    }
    if (state == IPreviewer::State::Paused && pendingPosition_ >= 0.0) {
        const double position = pendingPosition_;
        pendingPosition_ = -1.0;
        previewer_->seek(position);
        return;
    }
    if (state == IPreviewer::State::Paused && scrubRequested_) {
        previewer_->beginScrub();
        if (pendingScrubFrame_ >= 0) previewer_->scrubToFrame(pendingScrubFrame_);
    }
}

void PlayerController::onPositionChanged(double seconds) {
    currentTime_ = seconds;
    if (!previewingSource_) timelineTime_ = seconds;
    emit currentTimeChanged();
}

void PlayerController::onDurationChanged(double seconds) {
    duration_ = seconds;
    frameCount_ = previewer_ ? previewer_->frameCount() : 0;
    emit durationChanged();
    emit frameCountChanged();
    emit sourceMarkingChanged();
}

void PlayerController::onEndOfStream() {
    if (isPlaying_) {
        isPlaying_ = false;
        emit isPlayingChanged();
    }
    if (currentTime_ != duration_) {
        currentTime_ = duration_;
        emit currentTimeChanged();
    }
}

void PlayerController::onOpenFailed(const std::string& reason) {
    LOG_ERROR("PlayerController: open failed — {}", reason);
    closeFile();
    emit playbackFailed(QString::fromUtf8(reason.c_str()));
}

void PlayerController::onEffectGraphChanged(const std::string& path) {
    effectGraphPath_ = QString::fromStdString(path);
    emit effectGraphPathChanged();
}

void PlayerController::onEffectGraphFailed(const std::string& message) {
    emit effectGraphLoadFailed(QString::fromStdString(message));
}

void PlayerController::onMonitorChanged(const std::string& status) {
    if (videoOutput_) emit videoOutput_->monitorStatusChanged(QString::fromStdString(status));
}

void PlayerController::onRenderFailed(const std::string& message) {
    emit playbackFailed(tr("Preview render failed: %1").arg(QString::fromStdString(message)));
}

} // namespace ui
} // namespace heisenberg
