#pragma once

#include <Preview/IPreviewer.hpp>

#include <QObject>
#include <QString>
#include <atomic>
#include <cstdint>
#include <memory>

class VideoWidget;

namespace heisenberg {
namespace ui {

class EditorSession;

class PlayerController : public QObject, public heisenberg::IPreviewer::Listener {
    Q_OBJECT

    Q_PROPERTY(bool    isPlaying   READ isPlaying   NOTIFY isPlayingChanged)
    Q_PROPERTY(double  currentTime READ currentTime NOTIFY currentTimeChanged)
    Q_PROPERTY(double  duration    READ duration    NOTIFY durationChanged)
    Q_PROPERTY(qint64  frameCount  READ frameCount  NOTIFY frameCountChanged)
    Q_PROPERTY(bool    isSeekable  READ isSeekable  NOTIFY isSeekableChanged)
    Q_PROPERTY(QString currentFile READ currentFile NOTIFY currentFileChanged)
    Q_PROPERTY(QString effectGraphPath READ effectGraphPath
               NOTIFY effectGraphPathChanged)

public:
    explicit PlayerController(EditorSession* session, QObject* parent = nullptr);
    ~PlayerController() override;

    bool    isPlaying()   const {
        return isPlaying_;
    }
    double  currentTime() const {
        return currentTime_;
    }
    double  duration()    const {
        return duration_;
    }
    qint64  frameCount()  const {
        return frameCount_;
    }
    bool    isSeekable()  const {
        return isSeekable_;
    }
    QString currentFile() const {
        return currentFile_;
    }
    QString effectGraphPath() const {
        return effectGraphPath_;
    }
    bool previewingSource() const {
        return previewingSource_;
    }
    QString currentSourceMediaRef() const {
        return currentSourceMediaRef_;
    }
    bool sourceMarkingAvailable() const;
    std::optional<effects::EffectGraph> effectGraphSnapshot() const;
    void showTimeline(qint64 focusFrame = -1);
    void previewAsset(const QString& mediaRef);

public slots:
    void play();
    void pause();
    void togglePlayPause();
    void seek(double seconds);
    void seekTimelineFrame(qint64 frameIndex);
    void beginScrub();
    void scrubToFrame(qint64 frameIndex);
    void endScrub(qint64 frameIndex);
    void stepForward(int frames = 1);
    void stepBackward(int frames = 1);
    void goToStart();
    void goToEnd();
    void markSourceIn();
    void markSourceOut();
    void clearSourceRange();

    bool openFile(const QString& path);
    bool openPlaylist(const QString& path);
    void openEffectGraph(const QString& path);
    void closeFile();

    void shutdown();
    void bindVideoOutput(VideoWidget* widget);
    void setHardwareDecode(bool enabled);
    bool setFilterParameter(const QString& filterId,
                            const QString& name,
                            float value);
    bool getFilterParameter(const QString& filterId,
                            const QString& name,
                            float& value) const;

signals:
    void isPlayingChanged();
    void currentTimeChanged();
    void durationChanged();
    void frameCountChanged();
    void isSeekableChanged();
    void currentFileChanged();
    void effectGraphPathChanged();
    void effectGraphLoadFailed(const QString& message);
    void previewModeChanged(bool source, const QString& name);
    void sourceMarkingChanged();
    void playbackFailed(const QString& message);

private:
    bool openSource(const QString& path, const std::string& mediaRef = {});
    void onStateChanged(heisenberg::IPreviewer::State state) override;
    void onPositionChanged(double seconds) override;
    void onDurationChanged(double seconds) override;
    void onEndOfStream() override;
    void onOpenFailed(const std::string& reason) override;
    void onEffectGraphChanged(const std::string& path) override;
    void onEffectGraphFailed(const std::string& message) override;
    void onMonitorChanged(const std::string&) override;
    void onRenderFailed(const std::string& message) override;

    bool    isPlaying_   = false;
    double  currentTime_ = 0.0;
    double  duration_    = 0.0;
    qint64  frameCount_  = 0;
    bool    isSeekable_  = false;
    QString currentFile_;
    QString effectGraphPath_;

    std::unique_ptr<heisenberg::IPreviewer> previewer_;
    std::shared_ptr<std::atomic<bool>> previewerAlive_;
    VideoWidget* videoOutput_ = nullptr;
    bool shutdownDone_ = false;
    EditorSession* session_;
    bool previewingSource_ = false;
    ColorSettings sourceColors_;
    QString currentSourceMediaRef_;
    bool sourceReady_ = false;
    double timelineTime_ = 0.0;
    double pendingPosition_ = -1.0;
    bool scrubRequested_ = false;
    qint64 pendingScrubFrame_ = -1;
};

} // namespace ui
} // namespace heisenberg
