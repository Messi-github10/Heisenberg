#pragma once

#include <Models/MediaManifest.hpp>
#include <Models/Timeline.hpp>

#include <QWidget>
#include <QPixmap>
#include <QHash>
#include <QStringList>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace heisenberg::ui { class EditorSession; }
namespace heisenberg { enum class TrimEdge; struct EditResult; }

class QMouseEvent;
class QPaintEvent;
class QWheelEvent;
class QColor;
class QMimeData;
class QKeyEvent;
class QContextMenuEvent;
class QResizeEvent;
class QScrollBar;

class TimelineWidget final : public QWidget {
    Q_OBJECT

public:
    explicit TimelineWidget(QWidget* parent = nullptr);

    void setSession(heisenberg::ui::EditorSession* session);
    void refreshProject();
    qint64 currentFrame() const {
        return currentFrame_;
    }
    QString selectedClipId() const {
        return QString::fromStdString(selectedClipId_);
    }
    QStringList selectedClipIds() const;
    bool cancelInteraction();
    void setSnappingEnabled(bool enabled);
    bool snappingEnabled() const {
        return snappingEnabled_;
    }
    void setInsertMode(bool enabled);
    bool insertMode() const {
        return insertMode_;
    }
    void splitSelectedClip();
    void removeSelectedClip();
    void rippleDeleteSelectedClip();
    void editSelectedClipAudio();
    void editSelectedClipGrade();
    void editSelectedClipColorGrade();
    void setColorGradePanelEnabled(bool enabled);
    void setClipPropertiesPanelEnabled(bool enabled);
    void setFrameCount(qint64 frameCount);
    void setCurrentFrame(qint64 frame);
    void setPlaying(bool playing);
    void fitToContent();
    void setThumbnail(const QString& id, const QPixmap& thumbnail);
    int zoomPercent() const;
    void setZoomPercent(int percent);
    void zoomIn();
    void zoomOut();

    QString timelineName() const;
    int framesPerSecond() const;
    QString targetTrackForMedia(const QString& mediaRef) const;
    void editSelectedClipAppearance();

public slots:
    void addVideoTrack();
    void addAudioTrack();

signals:
    void zoomChanged(int percent);
    void selectedClipChanged(const QString& clipId);
    void selectedClipsChanged(const QStringList& clipIds);
    void clipClicked();
    void colorGradeRequested(const QString& clipId);
    void clipPropertiesRequested(const QString& clipId);
    void currentFrameChanged(qint64 frameIndex);
    void timelineActivated();
    void scrubStarted();
    void scrubFrameRequested(qint64 frameIndex);
    void scrubFinished(qint64 frameIndex);
    void editRequested();
    void editFailed(const QString& reason);

protected:
    void contextMenuEvent(QContextMenuEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    bool event(QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

private:
    struct Lane;
    void setSelectedClipId(const std::string& clipId);
    void setSelection(std::unordered_set<std::string> ids, const std::string& primary);
    void updateMarquee(const QPointF& point);
    QRectF clipRectangle(const heisenberg::Clip& clip, const Lane& lane) const;
    void selectTrack(const std::string& trackId);
    void addTrack(heisenberg::ClipType type);
    void toggleTrack(const std::string& trackId, bool hidden);
    void mutate(const std::function<heisenberg::EditResult(heisenberg::ui::EditorSession&)>& command);
    void trackContextMenu(const QPoint& position, const QPoint& globalPosition);
    int contentRight() const;
    void updateVerticalScrollBar();
    const heisenberg::Timeline* timeline() const;
    qint64 contentFrameCount() const;
    qint64 frameAtX(double x) const;
    double xForFrame(qint64 frame) const;
    double maximumScrollOffset() const;
    void clampView();
    void setZoom(double zoom, double anchorX);
    void updateScrub(double x, bool finished);
    void storeCurrentFrame(qint64 frame);
    void refreshAppearanceMarkers();
    std::string clipAt(const QPointF& point) const;
    QString clipName(const heisenberg::Clip& clip) const;
    QColor clipColor(heisenberg::ClipType type, bool missing) const;
    QString formatTimecode(qint64 frame) const;
    QString mediaFromMime(const QMimeData* mime) const;
    qint64 dropFrameAtX(double x) const;
    struct Lane {
        const heisenberg::Track* track = nullptr;
        heisenberg::ClipType type = heisenberg::ClipType::Video;
        double top = 0.0;
        double height = 44.0;
    };
    std::vector<Lane> lanes() const;
    std::optional<Lane> laneAt(const QPointF& point) const;
    std::optional<Lane> laneForTrack(const std::string& trackId) const;
    struct DropDestination {
        std::string trackId;
        bool createNewTrack = false;
        double top = 0.0;
        double height = 44.0;
    };
    std::optional<DropDestination> dropDestination(const QPointF& point, heisenberg::ClipType type,
                                                   bool allowPlaceholder, bool allowNewTrack) const;
    void updateClipMove(const QPointF& point, Qt::KeyboardModifiers modifiers);
    std::optional<heisenberg::TrimEdge> trimEdgeAt(const heisenberg::Clip& clip, double x) const;

    struct MoveMember {
        std::string clipId;
        std::string trackId;
        std::string targetTrackId;
        heisenberg::ClipType type = heisenberg::ClipType::Video;
        qint64 startFrame = 0;
        qint64 durationFrames = 0;
        qint64 targetFrame = 0;
    };
    struct ClipMove {
        std::vector<MoveMember> members;
        std::string timelineId;
        std::string clipId;
        std::string trackId;
        std::string targetTrackId;
        heisenberg::ClipType type = heisenberg::ClipType::Video;
        QPointF pressPosition;
        QPointF lastPosition;
        double grabOffsetFrames = 0.0;
        std::optional<heisenberg::TrimEdge> trimEdge;
        qint64 originalStartFrame = 0;
        qint64 originalEndFrame = 0;
        qint64 minEdgeFrame = 0;
        qint64 maxEdgeFrame = 0;
        qint64 targetEdgeFrame = 0;
        bool sourceLimited = false;
        qint64 durationFrames = 0;
        qint64 targetFrame = 0;
        qint64 playheadFrame = 0;
        std::optional<qint64> snapFrame;
        Qt::KeyboardModifiers modifiers = Qt::NoModifier;
        bool dragging = false;
        bool validDrop = false;
        bool createNewTrack = false;
    };
    std::optional<ClipMove> clipMove_;
    struct Marquee {
        QPointF pressPosition;
        QPointF anchor;
        QPointF lastPosition;
        QRectF rectangle;
        std::unordered_set<std::string> baseline;
        std::unordered_set<std::string> hits;
        bool additive = false;
        bool dragging = false;
    };
    std::optional<Marquee> marquee_;
    std::unordered_set<std::string> selectedClipIds_;
    bool snappingEnabled_ = true;
    bool insertMode_ = false;
    bool editInProgress_ = false;
    bool colorGradePanelEnabled_ = false;
    bool clipPropertiesPanelEnabled_ = false;

    heisenberg::ui::EditorSession* session_ = nullptr;
    std::unordered_map<std::string, std::vector<int64_t>> appearanceMarkerFrames_;
    std::unordered_map<std::string, std::string> mediaNames_;
    std::unordered_set<std::string> missingMedia_;
    QString draggedMedia_;
    qint64 dropFrame_ = 0;
    std::optional<DropDestination> dropDestination_;
    qint64 playbackFrameCount_ = 0;
    qint64 currentFrame_ = 0;
    QHash<QString, QPixmap> thumbnails_;
    double pixelsPerFrame_ = 4.0;
    double scrollOffset_ = 0.0;
    bool playing_ = false;
    bool scrubbing_ = false;
    QScrollBar* verticalScrollBar_ = nullptr;
    std::string selectedTrackId_;
    std::string videoTargetTrackId_;
    std::string audioTargetTrackId_;
    std::string selectedClipId_;
    std::string hoveredClipId_;
};
