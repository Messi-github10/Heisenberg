//
// Created by NiceFold on 2026/7/15.
//

#include "MainWidget/MainWindow.hpp"
#include "MainWidget/TimelineWidget.hpp"
#include "MainWidget/VideoWidget.hpp"
#include "MainWidget/MediaPoolWidget.hpp"
#include "MainWidget/MediaInfoPanel.hpp"
#include "MainWidget/ColorGradePanel.hpp"
#include "MainWidget/ClipPropertiesPanel.hpp"
#include <QTabWidget>
#include <QTabBar>
#include <QSignalBlocker>
#include "EditorIcons.hpp"
#include "MainWidget/RoundedPanel.hpp"
#include "Backend/EditorSession.hpp"
#include "Backend/MediaInfoProbe.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QFontComboBox>
#include <QColorDialog>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <RenderEngine/ColorManagement/Core/ColorConfiguration.hpp>
#include <QFormLayout>
#include <QTableWidget>
#include <QHeaderView>
#include <QAction>
#include <QActionGroup>
#include <QShortcut>
#include <QCloseEvent>
#include <QFutureWatcher>
#include <QtConcurrent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <Resources/ResourceSystem.hpp>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QSlider>
#include <QSplitter>
#include <QStatusBar>
#include <QStyle>
#include <QToolBar>
#include <QToolButton>
#include <QWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {
class EditorMenuBar final : public QMenuBar {
public:
    explicit EditorMenuBar(QWidget* parent) : QMenuBar(parent), project_(new QLabel(this)) {
        project_->setAlignment(Qt::AlignCenter);
        project_->setStyleSheet("color: #eee; font-size: 12px; font-weight: 600;");
    }

    void setProjectTitle(const QString& title) {
        project_->setToolTip(title);
        layoutTitle();
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QMenuBar::resizeEvent(event);
        layoutTitle();
    }

private:
    void layoutTitle() {
        const auto items = actions();
        const int edge = items.isEmpty() ? 0 : actionGeometry(items.last()).right() + 12;
        const int available = width() - 2 * edge;
        project_->setVisible(available >= 90);
        if (available < 90) return;
        project_->setGeometry(edge, 0, available, height());
        project_->setText(project_->fontMetrics().elidedText(project_->toolTip(), Qt::ElideMiddle, available));
    }
    QLabel* project_;
};
}

// Center the native Vulkan surface without stretching the video to fill the panel.
class MainWindow::PlayerCanvas final : public QWidget {
public:
    explicit PlayerCanvas(QWidget* parent) : QWidget(parent), video(new VideoWidget(this)) {
        setMinimumHeight(70);
    }

    void setFrameSize(QSize size) {
        frameSize_ = size;
        fit();
    }

    VideoWidget* const video;

protected:
    void resizeEvent(QResizeEvent*) override { fit(); }

private:
    void fit() {
        if (size().isEmpty()) return;
        const QSize target = frameSize_.isEmpty() ? size() : frameSize_.scaled(size(), Qt::KeepAspectRatio);
        video->setGeometry((width() - target.width()) / 2, (height() - target.height()) / 2,
                           std::max(1, target.width()), std::max(1, target.height()));
    }
    QSize frameSize_;
};

MainWindow::MainWindow(heisenberg::ui::EditorSession* session, QWidget* parent)
    : QMainWindow(parent), session_(session) {
    setWindowTitle("Heisenberg");
    resize(1440, 880);
    setMinimumSize(760, 500);
    setupUi();
    setupConnections();
    updateProjectTitle();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (!confirmDiscardChanges()) { event->ignore(); return; }
    emit aboutToClose();
    QMainWindow::closeEvent(event);
}

void MainWindow::setupUi() {
    using editor_icons::glyph;
    setStyleSheet(R"(
        QMainWindow, QMenuBar, QStatusBar, QWidget#workspace, QWidget#editorSplit,
        QSplitter::handle { background: #151515; color: #ededed; }
        QMenuBar { padding: 3px 6px; spacing: 2px; }
        QMenuBar::item { padding: 5px 9px; border-radius: 4px; }
        QMenuBar::item:selected, QMenu::item:selected { background: #3b3b3b; }
        QMenu { background: #292929; color: #eee; padding: 4px; border: 1px solid #444; }
        QMenu::item { padding: 6px 26px; }
        QMenu::item:disabled { color: #777; }
        QMenu::separator { height: 1px; background: #414141; margin: 3px; }
        QLabel#brand { font-size: 14px; font-weight: 700; padding: 0 16px 0 8px; color: white; }
        QToolButton { color: #eee; background: transparent; border: 0; border-radius: 4px; padding: 4px; }
        QToolButton:hover { background: #414141; }
        QToolButton:checked { color: #00d3da; background: #183839; }
        QToolButton:disabled, QPushButton:disabled { color: #767676; }
        QToolButton#exportButton { background: #00bfc7; padding: 4px 14px; margin-right: 6px;
                                    color: white; font-weight: 600; }
        QToolButton#exportButton:hover { background: #00a9b0; }
        QToolBar { background: #252525; border: 0; border-bottom: 1px solid #191919; spacing: 5px; padding: 0 8px; }
        QToolBar::separator { width: 1px; background: #424242; margin: 5px; }
        QToolBar QComboBox { color: #eee; background: #343434; border: 0; border-radius: 3px; padding: 4px 8px; }
        QToolBar QComboBox QAbstractItemView { color: white; background: #303030; selection-background-color: #006467; }
        QWidget#mediaPool, QWidget#mediaInfo, QWidget#previewPanel { background: transparent; color: #ececec; }
        QWidget#mediaPool QLabel, QWidget#previewPanel QLabel, QWidget#mediaInfo QLabel { color: #ddd; }
        QWidget#previewPanel QLabel#playerTitle, QWidget#mediaHeader {
            background: #303030; border-bottom: 1px solid #191919; font-weight: 600; padding-left: 12px; }
        QListWidget { background: transparent; border: 0; outline: 0; }
        QLineEdit { background: #1c1c1c; border: 1px solid #393939; border-radius: 4px;
                    padding: 5px; color: #eee; selection-background-color: #007a82; }
        QLineEdit:focus { border-color: #00bbc2; }
        QPushButton { background: #393939; border: none; border-radius: 4px; padding: 5px 9px; color: #eee; }
        QPushButton:hover { background: #474747; }
        QScrollBar:vertical { background: transparent; width: 8px; margin: 0; }
        QScrollBar::handle:vertical { background: #505050; min-height: 24px; border-radius: 4px; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
        QSlider#timelineZoom::groove:horizontal, QSlider#sourceSeek::groove:horizontal {
            background: #505050; height: 3px; }
        QSlider#timelineZoom::handle:horizontal, QSlider#sourceSeek::handle:horizontal {
            background: #fff; width: 8px; margin: -4px 0; border-radius: 3px; }
        QSlider#timelineZoom::sub-page:horizontal, QSlider#sourceSeek::sub-page:horizontal { background: #00c5cb; }
    )");

    setMenuBar(new EditorMenuBar(this));
    auto* brand = new QLabel("Heisenberg", this);
    brand->setObjectName("brand");
    menuBar()->setCornerWidget(brand, Qt::TopLeftCorner);
    auto* fileMenu = menuBar()->addMenu(tr("File"));
    auto* openProjectAction = fileMenu->addAction(
        style()->standardIcon(QStyle::SP_DirOpenIcon), tr("Open Berg Project..."));
    openProjectAction->setShortcut(QKeySequence::Open);
    auto* openVideoAction = fileMenu->addAction(
        style()->standardIcon(QStyle::SP_FileIcon), tr("Open Media..."));
    auto* openGraphAction = fileMenu->addAction(tr("Open Effect Graph..."));
    auto* importAction = fileMenu->addAction(tr("Import Media..."));
    importAction->setShortcut(QKeySequence("Ctrl+I"));
    fileMenu->addSeparator();
    auto* saveAction = fileMenu->addAction(tr("Save Project"));
    saveAction->setShortcut(QKeySequence::Save);
    auto* saveAsAction = fileMenu->addAction(tr("Save Project As..."));
    saveAsAction->setShortcut(QKeySequence::SaveAs);

    auto* editMenu = menuBar()->addMenu(tr("Edit"));
    auto* undoAction = editMenu->addAction(tr("Undo"));
    undoAction->setShortcut(QKeySequence::Undo);
    auto* redoAction = editMenu->addAction(tr("Redo"));
    redoAction->setShortcuts({QKeySequence::Redo, QKeySequence("Ctrl+Shift+Z")});
    auto* splitAction = editMenu->addAction(tr("Split at Playhead"));
    splitAction->setObjectName("splitAtPlayhead");
    splitAction->setToolTip(tr("Select a clip, place the playhead inside it, then split (S when the timeline has focus)."));
    auto* rippleAction = editMenu->addAction(tr("Ripple Delete Selected Clip"));
    rippleAction->setObjectName("rippleDeleteClip");
    rippleAction->setToolTip(tr("Delete the selected clip and close its duration on this track (Shift+Delete in the timeline)."));

    auto* exportAction = fileMenu->addAction(tr("Export Timeline..."));
    exportAction->setObjectName("exportTimeline");
    auto* exportButton = new QToolButton(this);
    exportButton->setObjectName("exportButton");
    exportButton->setDefaultAction(exportAction);
    exportButton->setText(tr("Export"));
    exportButton->setIcon(glyph(0xe898));
    exportButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    menuBar()->setCornerWidget(exportButton, Qt::TopRightCorner);
    auto* colorAction = editMenu->addAction(tr("Color Settings..."));
    colorAction->setObjectName("colorSettings");
    connect(colorAction, &QAction::triggered, this, &MainWindow::showColorSettings);
    connect(exportAction, &QAction::triggered, this, [this] {
        finishInspectorEditing();
        emit exportTimelineRequested();
    });
    auto* playbackMenu = menuBar()->addMenu(tr("Playback"));
    playPauseAction_ = playbackMenu->addAction(
        style()->standardIcon(QStyle::SP_MediaPlay), tr("Play / Pause"));
    playPauseAction_->setShortcut(Qt::Key_Space);
    hardwareDecodeAction_ = playbackMenu->addAction(tr("Hardware Decode"));
    hardwareDecodeAction_->setCheckable(true);
    hardwareDecodeAction_->setChecked(true);
    auto* resourceAction = playbackMenu->addAction(tr("GPU and Memory"));
    connect(resourceAction, &QAction::triggered, this, [this] {
        using namespace heisenberg::resource;
        auto& resources = applicationResources();
        auto devices = resources.devices();
        if (!devices.version) devices = resources.start();
        auto state = resources.snapshot();
        QStringList lines;
        for (const auto& d : devices.items) {
            if (d.software) continue;
            QStringList roles;
            if (d.d3d) roles << "D3D11";
            if (d.vulkan) roles << "Vulkan";
            if (state.vulkan.id == d.id) roles << tr("rendering");
            if (state.lastInput.id == d.id) roles << tr("last hardware input");
            lines << QString("%1  ·  %2  ·  %3").arg(QString::fromStdString(d.name))
                     .arg(d.id).arg(roles.join(", "));
            for (const auto& m : state.memory) {
                if (m.domain.adapter == d.id && m.domain.kind == Kind::Local)
                    lines << tr("Local usage %1 MiB of %2 MiB").arg(m.usage>>20).arg(m.budget>>20);
            }
        }
        if (state.lastTransfer == Transfer::Host) lines << tr("Last input: D3D11VA via system memory");
        if (state.lastTransfer == Transfer::Copy) lines << tr("Last input: D3D11 GPU copy to shared texture");
        if (state.lastTransfer == Transfer::Shared) lines << tr("Last input: D3D11 shared texture");
        if (state.lastTransfer == Transfer::Software) lines << tr("Last input: software upload");
        lines << tr("CPU pool %1 MiB, idle %2 MiB").arg(state.accounts[{}].tracked>>20).arg(state.idleCpu>>20);
        QMessageBox::information(this,tr("GPU and Memory"),lines.join("\n"));
    });
    auto* timelinePreviewAction = playbackMenu->addAction(tr("Return to Timeline"));
    timelinePreviewAction->setShortcut(QKeySequence("Escape"));

    auto* timelineMenu = menuBar()->addMenu(tr("Timeline"));
    auto* addVideoTrack = timelineMenu->addAction(tr("Add Video Track"));
    addVideoTrack->setObjectName("addVideoTrack");
    auto* addAudioTrack = timelineMenu->addAction(tr("Add Audio Track"));
    addAudioTrack->setObjectName("addAudioTrack");
    timelineMenu->addSeparator();
    auto* addTitle = timelineMenu->addAction(tr("Add Title…"));
    auto* addCaption = timelineMenu->addAction(tr("Add Subtitle…"));
    auto* changeText = timelineMenu->addAction(tr("Edit Selected Text…"));
    auto* playback = timelineMenu->addAction(tr("Speed and Reverse…"));
    addTitle->setObjectName("addTitle");
    addCaption->setObjectName("addSubtitle");
    changeText->setObjectName("editText");
    playback->setObjectName("editPlayback");
    connect(addTitle, &QAction::triggered, this, [this] { editTitle(false, false); });
    connect(addCaption, &QAction::triggered, this, [this] { editTitle(true, false); });
    connect(changeText, &QAction::triggered, this, [this] { editTitle(false, true); });
    connect(playback, &QAction::triggered, this, &MainWindow::editPlayback);
    timelineMenu->addSeparator();
    auto* zoomOutAction = timelineMenu->addAction(tr("Zoom Out"));
    zoomOutAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Minus));
    auto* zoomInAction = timelineMenu->addAction(tr("Zoom In"));
    zoomInAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Plus));
    auto* fitAction = timelineMenu->addAction(tr("Fit Timeline"));
    fitAction->setShortcut(QKeySequence(Qt::Key_F));
    auto* snapAction = timelineMenu->addAction(tr("Snap"));
    snapAction->setCheckable(true);
    snapAction->setChecked(true);
    snapAction->setToolTip(tr("Snap clip edges to clips, playhead and timeline start. Hold Shift to bypass."));
    auto* placementGroup = new QActionGroup(this);
    auto* overwriteMode = timelineMenu->addAction(tr("Overwrite Media Drops"));
    overwriteMode->setObjectName("overwritePlacementMode");
    auto* insertMode = timelineMenu->addAction(tr("Insert Media Drops"));
    insertMode->setObjectName("insertPlacementMode");
    for (auto* action : {overwriteMode, insertMode}) {
        action->setCheckable(true);
        placementGroup->addAction(action);
    }
    overwriteMode->setChecked(true);
    insertMode->setToolTip(tr("New media shifts subsequent clips on its track. Existing clip dragging is unchanged."));

    auto* timelinePanel = new QWidget;
    timelinePanel->setMinimumHeight(182);
    auto* timelineLayout = new QVBoxLayout(timelinePanel);
    timelineLayout->setContentsMargins(0, 0, 0, 0);
    timelineLayout->setSpacing(0);
    auto* toolbar = new QToolBar(timelinePanel);
    toolbar->setObjectName("timelineTools");
    toolbar->setIconSize(QSize(18, 18));
    toolbar->setFixedHeight(36);
    toolbar->setStyleSheet("QToolButton { padding: 1px 4px; }");
    timelineLayout->addWidget(toolbar);
    auto* addTrack = new QToolButton(toolbar);
    addTrack->setIcon(glyph(0xe710));
    addTrack->setToolTip(tr("Add track"));
    addTrack->setPopupMode(QToolButton::InstantPopup);
    auto* tracks = new QMenu(addTrack);
    tracks->addActions({addVideoTrack, addAudioTrack});
    addTrack->setMenu(tracks);
    toolbar->addWidget(addTrack);
    auto tool = [toolbar](QAction* action, char16_t icon) {
        action->setIcon(editor_icons::glyph(icon));
        toolbar->addAction(action);
    };
    toolbar->addSeparator();
    tool(undoAction, 0xe7a7);
    tool(redoAction, 0xe7a6);
    toolbar->addSeparator();
    tool(splitAction, 0xe8c6);
    auto* deleteAction = editMenu->addAction(tr("Delete selected clips"));
    tool(deleteAction, 0xe74d);
    tool(rippleAction, 0xe751);
    toolbar->addSeparator();
    auto* placementMode = new QComboBox(toolbar);
    placementMode->setObjectName("mediaPlacementMode");
    placementMode->addItems({tr("Overwrite"), tr("Insert")});
    placementMode->setToolTip(tr("Placement mode for media dragged from the pool"));
    toolbar->addWidget(placementMode);
    connect(placementMode, &QComboBox::currentIndexChanged, this, [overwriteMode, insertMode](int index) {
        (index == 1 ? insertMode : overwriteMode)->setChecked(true);
    });
    connect(placementGroup, &QActionGroup::triggered, this, [placementMode, insertMode](QAction* action) {
        placementMode->setCurrentIndex(action == insertMode ? 1 : 0);
    });
    auto* toolSpacer = new QWidget(toolbar);
    toolSpacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolbar->addWidget(toolSpacer);
    tool(snapAction, 0xe71b);
    toolbar->addSeparator();
    tool(fitAction, 0xe9a6);
    tool(zoomOutAction, 0xe71f);
    auto* zoom = new QSlider(Qt::Horizontal, toolbar);
    zoom->setObjectName("timelineZoom");
    zoom->setToolTip(tr("Timeline zoom"));
    zoom->setRange(0, 100);
    zoom->setFixedWidth(100);
    toolbar->addWidget(zoom);
    tool(zoomInAction, 0xe8a3);

    auto* splitter = new QSplitter(Qt::Vertical, this);
    splitter->setObjectName("editorSplit");
    splitter->setChildrenCollapsible(false);
    splitter->setHandleWidth(1);
    auto* workspace = new QSplitter(Qt::Horizontal, splitter);
    workspace->setObjectName("workspace");
    workspace->setChildrenCollapsible(false);
    workspace->setHandleWidth(1);
    mediaPool_ = new MediaPoolWidget(session_, workspace);
    auto* previewPanel = new QWidget(workspace);
    previewPanel->setObjectName("previewPanel");
    previewPanel->setFocusPolicy(Qt::StrongFocus);
    auto* previewLayout = new QVBoxLayout(previewPanel);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    previewLayout->setSpacing(0);
    playerTitle_ = new QLabel(tr("Player"), previewPanel);
    playerTitle_->setObjectName("playerTitle");
    playerTitle_->setFixedHeight(42);
    playerTitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    auto* playerHeader = new QHBoxLayout;
    playerHeader->addWidget(playerTitle_, 1);
    auto* monitorStatus = new QLabel(previewPanel);
    monitorStatus->setObjectName("monitorStatus");
    monitorStatus->setWordWrap(true);
    monitorStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    playerHeader->addWidget(monitorStatus, 2);
    auto* quality = new QComboBox(previewPanel);
    quality->setObjectName("previewResolution");
    quality->setToolTip(tr("Preview resolution"));
    quality->addItems({tr("Full"), tr("1/2"), tr("1/4")});
    playerHeader->addWidget(quality);
    auto* monitorMode = new QComboBox(previewPanel);
    monitorMode->setObjectName("monitorMode");
    monitorMode->addItems({tr("Auto"),tr("SDR monitor"),tr("HDR monitor")});
    playerHeader->addWidget(monitorMode);
    previewLayout->addLayout(playerHeader);
    canvas_ = new PlayerCanvas(previewPanel);
    videoWidget_ = canvas_->video;
    connect(quality, &QComboBox::currentIndexChanged, videoWidget_, [this](int index) {
        if (index >= 0 && index < 3) emit videoWidget_->previewDivisorChanged(1u << index);
    });
    connect(monitorMode, &QComboBox::currentIndexChanged, videoWidget_, &VideoWidget::monitorModeChanged);
    connect(videoWidget_, &VideoWidget::monitorStatusChanged, monitorStatus, &QLabel::setText);
    videoWidget_->setFocusPolicy(Qt::StrongFocus);
    previewLayout->addWidget(canvas_, 1);

    sourceControls_ = new QWidget(previewPanel);
    auto* sourceLayout = new QVBoxLayout(sourceControls_);
    sourceLayout->setContentsMargins(9, 7, 9, 7);
    sourceLayout->setSpacing(4);
    sourceSlider_ = new QSlider(Qt::Horizontal, sourceControls_);
    sourceSlider_->setObjectName("sourceSeek");
    sourceSlider_->setRange(0, 1000);
    sourceSlider_->setEnabled(false);
    sourceSlider_->hide();
    sourceLayout->addWidget(sourceSlider_);
    sourceRangeControls_ = new QWidget(sourceControls_);
    sourceRangeControls_->setObjectName("sourceRangeControls");
    auto* rangeLayout = new QVBoxLayout(sourceRangeControls_);
    rangeLayout->setContentsMargins(0, 0, 0, 0);
    rangeLayout->setSpacing(3);
    auto* markButtons = new QHBoxLayout;
    markInAction_ = new QAction(tr("Mark In (I)"), this);
    markInAction_->setObjectName("markSourceIn");
    markOutAction_ = new QAction(tr("Mark Out (O)"), this);
    markOutAction_->setObjectName("markSourceOut");
    clearRangeAction_ = new QAction(tr("Clear Range"), this);
    clearRangeAction_->setObjectName("clearSourceRange");
    for (auto* action : {markInAction_, markOutAction_, clearRangeAction_}) {
        action->setEnabled(false);
        auto* button = new QToolButton(sourceRangeControls_);
        button->setDefaultAction(action);
        markButtons->addWidget(button);
    }
    markButtons->addStretch();
    rangeLayout->addLayout(markButtons);
    sourceRangeLabel_ = new QLabel(sourceRangeControls_);
    sourceRangeLabel_->setObjectName("sourceRangeLabel");
    sourceRangeLabel_->setWordWrap(true);
    rangeLayout->addWidget(sourceRangeLabel_);
    sourceRangeControls_->hide();
    sourceLayout->addWidget(sourceRangeControls_);
    connect(markInAction_, &QAction::triggered, this, &MainWindow::markSourceInRequested);
    connect(markOutAction_, &QAction::triggered, this, &MainWindow::markSourceOutRequested);
    connect(clearRangeAction_, &QAction::triggered, this, &MainWindow::clearSourceRangeRequested);
    for (const auto& binding : {std::pair{Qt::Key_I, markInAction_}, std::pair{Qt::Key_O, markOutAction_}}) {
        auto* shortcut = new QShortcut(QKeySequence(binding.first), previewPanel);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        shortcut->setAutoRepeat(false);
        connect(shortcut, &QShortcut::activated, binding.second, &QAction::trigger);
    }

    auto* transport = new QGridLayout;
    transport->setColumnStretch(0, 1);
    transport->setColumnStretch(2, 1);
    transport->setContentsMargins(0, 0, 0, 0);
    currentTimeLabel_ = new QLabel("00:00:00:00", sourceControls_);
    durationLabel_ = new QLabel("00:00:00:00", sourceControls_);
    currentTimeLabel_->setStyleSheet("font: 11px Consolas; color: #00d3da;");
    durationLabel_->setStyleSheet("font: 11px Consolas; color: #ddd;");
    auto* playButton = new QToolButton(sourceControls_);
    playPauseAction_->setIcon(glyph(0xe768));
    playButton->setDefaultAction(playPauseAction_);
    playButton->setIconSize(QSize(20, 20));
    auto* timecodes = new QHBoxLayout;
    timecodes->setSpacing(8);
    timecodes->addWidget(currentTimeLabel_);
    timecodes->addWidget(durationLabel_);
    timecodes->addStretch();
    transport->addLayout(timecodes, 0, 0);
    transport->addWidget(playButton, 0, 1);
    auto* back = new QToolButton(sourceControls_);
    back->setDefaultAction(timelinePreviewAction);
    back->setIcon(glyph(0xe72b));
    back->setFixedWidth(26);
    // Balance the two timecodes with an equal right-hand control area when space allows.
    auto* rightControls = new QWidget(sourceControls_);
    auto* rightLayout = new QHBoxLayout(rightControls);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->addStretch();
    rightLayout->addWidget(back);
    rightControls->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto* expand = new QToolButton(sourceControls_);
    expand->setObjectName("expandPreview");
    expand->setIcon(glyph(0xe740));
    expand->setToolTip(tr("Expand or restore player"));
    expand->setCheckable(true);
    rightLayout->addWidget(expand);
    transport->addWidget(rightControls, 0, 2);
    sourceLayout->addLayout(transport);
    previewLayout->addWidget(sourceControls_);
    connect(sourceSlider_, &QSlider::sliderPressed, this, [this]() {
        if (isPlaying_) emit playPauseClicked();
    });
    connect(sourceSlider_, &QSlider::sliderReleased, this, [this]() {
        if (duration_ <= 0.0) return;
        emit sourceSeekRequested(duration_ * sourceSlider_->value() / 1000.0);
    });
    inspector_ = new QTabWidget(workspace);
    inspector_->setObjectName("previewInspector");
    inspector_->setDocumentMode(true);
    clipProperties_ = new ClipPropertiesPanel(session_, inspector_);
    colorGrade_ = new ColorGradePanel(session_, inspector_);
    mediaInfo_ = new MediaInfoPanel(inspector_);
    inspector_->addTab(clipProperties_, tr("Clip Properties"));
    inspector_->addTab(colorGrade_, tr("Color Grade"));
    inspector_->addTab(mediaInfo_, tr("Media Info"));
    inspector_->setMinimumWidth(340);
    inspector_->tabBar()->setDrawBase(false);
    inspector_->tabBar()->setExpanding(false);
    inspector_->setStyleSheet(R"(
        QTabWidget#previewInspector::pane { border: 0; background: #252525; }
        QTabWidget#previewInspector > QTabBar { background: #303030; }
        QTabWidget#previewInspector > QTabBar::tab { color: #ddd; background: #303030;
            padding: 0 12px; height: 40px; border-bottom: 2px solid transparent; }
        QTabWidget#previewInspector > QTabBar::tab:selected { color: #00d3da; border-color: #00c4ca; }
        QTabWidget#previewInspector > QTabBar::tab:hover { background: #383838; }
    )");
    auto* library = new RoundedPanel(mediaPool_, workspace);
    auto* monitor = new RoundedPanel(previewPanel, workspace);
    auto* properties = new RoundedPanel(inspector_, workspace);
    monitor->setMinimumSize(266, 202);
    workspace->addWidget(library);
    workspace->addWidget(monitor);
    workspace->addWidget(properties);
    workspace->setSizes({320, 310, 380});
    for (int i = 0; i < 3; ++i) workspace->setStretchFactor(i, 1);
    timelineWidget_ = new TimelineWidget(timelinePanel);
    timelineLayout->addWidget(timelineWidget_, 1);
    timelineWidget_->setSession(session_);
    connect(mediaPool_, &MediaPoolWidget::thumbnailReady, timelineWidget_, &TimelineWidget::setThumbnail);
    timelineWidget_->setColorGradePanelEnabled(true);
    timelineWidget_->setClipPropertiesPanelEnabled(true);
    splitter->addWidget(workspace);
    auto* tracksPanel = new RoundedPanel(timelinePanel, splitter);
    splitter->addWidget(tracksPanel);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({545, 455});
    setCentralWidget(splitter);
    statusBar()->setSizeGripEnabled(false);
    statusBar()->hide();
    connect(statusBar(), &QStatusBar::messageChanged, this, [this](const QString& message) {
        statusBar()->setVisible(!message.isEmpty());
    });
    connect(expand, &QToolButton::toggled, this, [library, properties, tracksPanel, expand](bool expanded) {
        library->setVisible(!expanded);
        properties->setVisible(!expanded);
        tracksPanel->setVisible(!expanded);
        expand->setIcon(editor_icons::glyph(expanded ? 0xe73f : 0xe740));
    });
    auto* fullscreen = playbackMenu->addAction(tr("Full Screen Player"));
    fullscreen->setObjectName("fullScreenPlayer");
    fullscreen->setShortcut(QKeySequence(Qt::Key_F11));
    fullscreen->setCheckable(true);
    connect(fullscreen, &QAction::toggled, this, [this, expand, previous = Qt::WindowStates{}, expanded = false](bool active) mutable {
        if (active) {
            previous = windowState();
            expanded = expand->isChecked();
            expand->setChecked(true);
            showFullScreen();
        } else {
            setWindowState(previous);
            expand->setChecked(expanded);
        }
        emit videoWidget_->monitorProbeRequested();
    });
    auto* leaveFullScreen = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    leaveFullScreen->setEnabled(false);
    connect(fullscreen, &QAction::toggled, leaveFullScreen, &QShortcut::setEnabled);
    connect(leaveFullScreen, &QShortcut::activated, fullscreen, [fullscreen] { fullscreen->setChecked(false); });
    connect(deleteAction, &QAction::triggered, timelineWidget_, &TimelineWidget::removeSelectedClip);
    zoom->setValue(timelineWidget_->zoomPercent());
    connect(zoom, &QSlider::valueChanged, timelineWidget_, &TimelineWidget::setZoomPercent);
    connect(timelineWidget_, &TimelineWidget::zoomChanged, zoom, [zoom](int percent) {
        QSignalBlocker guard(zoom);
        zoom->setValue(percent);
    });

    connect(openProjectAction, &QAction::triggered, this, [this]() {
        const QString path = QFileDialog::getExistingDirectory(
            this, tr("Open Berg Project Package"), QString(),
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
        if (!path.isEmpty()) loadProjectPackage(path);
    });
    connect(openVideoAction, &QAction::triggered, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Open Media"), QString(),
            tr("Media Files (*.mp4 *.mkv *.avi *.mov *.webm *.m4v *.mts *.m2ts *.mp3 *.wav *.aac *.m4a *.flac *.ogg *.png *.jpg *.jpeg *.webp *.bmp *.tif *.tiff *.exr);;"
               "Audio Files (*.mp3 *.wav *.aac *.m4a *.flac *.ogg);;All Files (*)"));
        if (!path.isEmpty()) {
            emit openFileRequested(path);
        }
    });
    connect(openGraphAction, &QAction::triggered, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Open Effect Graph"), QString(),
            tr("Effect Graphs (*.json);;All Files (*)"));
        if (!path.isEmpty()) emit openEffectGraphRequested(path);
    });
    connect(addVideoTrack, &QAction::triggered, timelineWidget_, &TimelineWidget::addVideoTrack);
    connect(addAudioTrack, &QAction::triggered, timelineWidget_, &TimelineWidget::addAudioTrack);
    connect(zoomOutAction, &QAction::triggered, timelineWidget_, &TimelineWidget::zoomOut);
    connect(zoomInAction, &QAction::triggered, timelineWidget_, &TimelineWidget::zoomIn);
    connect(fitAction, &QAction::triggered, timelineWidget_, &TimelineWidget::fitToContent);
    connect(importAction, &QAction::triggered, mediaPool_, &MediaPoolWidget::chooseFiles);
    connect(saveAction, &QAction::triggered, this, [this]() { saveProjectPackage(); });
    connect(saveAsAction, &QAction::triggered, this, [this]() { saveProjectPackage(true); });
    connect(undoAction, &QAction::triggered, this, [this]() {
        finishInspectorEditing();
        timelineWidget_->cancelInteraction();
        session_->undo();
    });
    connect(redoAction, &QAction::triggered, this, [this]() {
        finishInspectorEditing();
        timelineWidget_->cancelInteraction();
        session_->redo();
    });
    connect(snapAction, &QAction::toggled, timelineWidget_, &TimelineWidget::setSnappingEnabled);
    connect(splitAction, &QAction::triggered, timelineWidget_, &TimelineWidget::splitSelectedClip);
    connect(rippleAction, &QAction::triggered, timelineWidget_, &TimelineWidget::rippleDeleteSelectedClip);
    const auto updateSelectionActions = [this, splitAction, rippleAction, deleteAction] {
        deleteAction->setEnabled(!timelineWidget_->selectedClipIds().empty());
        const bool single = timelineWidget_->selectedClipIds().size() == 1;
        splitAction->setEnabled(single);
        rippleAction->setEnabled(single);
    };
    connect(timelineWidget_, &TimelineWidget::selectedClipsChanged, this, updateSelectionActions);
    updateSelectionActions();
    connect(insertMode, &QAction::toggled, timelineWidget_, &TimelineWidget::setInsertMode);
    connect(timelinePreviewAction, &QAction::triggered, this, [this, expand]() {
        if (expand->isChecked()) { expand->setChecked(false); return; }
        if (!timelineWidget_->cancelInteraction()) emit timelinePreviewRequested();
    });
}

void MainWindow::setupConnections() {
    connect(playPauseAction_, &QAction::triggered, this, &MainWindow::playPauseClicked);
    connect(hardwareDecodeAction_, &QAction::toggled, this, &MainWindow::hardwareDecodeToggled);
    connect(timelineWidget_, &TimelineWidget::scrubStarted, this, &MainWindow::scrubStarted);
    connect(timelineWidget_, &TimelineWidget::scrubFrameRequested,
            this, &MainWindow::scrubFrameRequested);
    connect(timelineWidget_, &TimelineWidget::scrubFinished, this, &MainWindow::scrubFinished);
    connect(timelineWidget_, &TimelineWidget::timelineActivated, this, [this]() {
        if (sourcePreview_) emit timelinePreviewRequested();
    });
    connect(mediaPool_, &MediaPoolWidget::previewRequested, this, &MainWindow::previewMediaRequested);
    connect(mediaPool_, &MediaPoolWidget::placeRequested, this, [this](const QString& ref) {
        finishInspectorEditing();
        timelineWidget_->cancelInteraction();
        const auto result = session_->placeMedia(ref, timelineWidget_->currentFrame(),
                                                  timelineWidget_->targetTrackForMedia(ref));
        if (!result.changed()) showError(QString::fromUtf8(result.message.c_str()));
    });
    connect(mediaPool_, &MediaPoolWidget::insertRequested, this, [this](const QString& ref) {
        finishInspectorEditing();
        timelineWidget_->cancelInteraction();
        const auto result = session_->insertMedia(ref, timelineWidget_->currentFrame(),
                                                   timelineWidget_->targetTrackForMedia(ref));
        if (!result.changed()) showError(QString::fromUtf8(result.message.c_str()));
    });
    connect(timelineWidget_, &TimelineWidget::editRequested, this, &MainWindow::finishInspectorEditing);
    connect(clipProperties_, &ClipPropertiesPanel::editRequested, colorGrade_, &ColorGradePanel::finishEditing);
    connect(colorGrade_, &ColorGradePanel::editRequested, this, [this] {
        clipProperties_->finishEditing();
        focusColorGradePreview();
    });
    connect(timelineWidget_, &TimelineWidget::currentFrameChanged, clipProperties_, &ClipPropertiesPanel::setCurrentFrame);
    connect(timelineWidget_, &TimelineWidget::selectedClipsChanged, this, [this](const QStringList& ids) {
        clipProperties_->setSelectionCount(ids.size());
    });
    connect(clipProperties_, &ClipPropertiesPanel::seekFrameRequested, this, [this](qint64 frame) {
        finishInspectorEditing();
        seekInspectorFrame(frame);
    });
    connect(clipProperties_, &ClipPropertiesPanel::editFailed, this, &MainWindow::showError);
    connect(session_, &heisenberg::ui::EditorSession::sourceRangeChanged, this, [this](const QString& ref) {
        if (ref == sourceMediaRef_) updateSourceRange();
    });
    connect(mediaPool_, &MediaPoolWidget::importFailed, this, &MainWindow::showError);
    connect(timelineWidget_, &TimelineWidget::selectedClipChanged, this, [this](const QString& id) {
        finishInspectorEditing();
        clipProperties_->setClip(id);
        colorGrade_->setClip(id);
    });
    // Selection starts on mouse press, before we know whether this is a move or trim.
    connect(timelineWidget_, &TimelineWidget::clipClicked, this, &MainWindow::focusColorGradePreview);
    connect(timelineWidget_, &TimelineWidget::clipPropertiesRequested, this, [this](const QString& id) {
        finishInspectorEditing();
        clipProperties_->setClip(id);
        inspector_->setCurrentWidget(clipProperties_);
        clipProperties_->setFocus(Qt::OtherFocusReason);
    });
    connect(timelineWidget_, &TimelineWidget::colorGradeRequested, this, [this](const QString& id) {
        finishInspectorEditing();
        colorGrade_->setClip(id);
        if (inspector_->currentWidget() == colorGrade_) focusColorGradePreview();
        else inspector_->setCurrentWidget(colorGrade_);
        colorGrade_->setFocus(Qt::OtherFocusReason);
    });
    connect(colorGrade_, &ColorGradePanel::editFailed, this, &MainWindow::showError);
    connect(inspector_, &QTabWidget::currentChanged, this, [this] {
        finishInspectorEditing();
        focusColorGradePreview();
    });
    connect(timelineWidget_, &TimelineWidget::editFailed, this, &MainWindow::showError);
    connect(session_, &heisenberg::ui::EditorSession::timelineChanged, this, &MainWindow::updatePlayerCanvas);
    connect(session_, &heisenberg::ui::EditorSession::dirtyChanged, this, &MainWindow::updateProjectTitle);
    connect(session_, &heisenberg::ui::EditorSession::projectChanged, this, &MainWindow::updateProjectTitle);
}

void MainWindow::focusColorGradePreview() {
    if (inspector_->currentWidget() != colorGrade_ || colorGrade_->clipId().isEmpty()) return;
    const auto* timeline = session_->editor().activeTimeline();
    const auto* clip = timeline ? timeline->clipById(colorGrade_->clipId().toStdString()) : nullptr;
    if (!clip || !heisenberg::isVisual(clip->mediaType)) return;
    const auto frame = timelineWidget_->currentFrame();
    if (!clip->contains(frame)) seekInspectorFrame(clip->startFrame);
    else if (sourcePreview_) seekInspectorFrame(frame);
}

void MainWindow::seekInspectorFrame(qint64 frame) {
    timelineWidget_->cancelInteraction();
    timelineWidget_->setCurrentFrame(frame);
    emit timelineSeekRequested(frame);
}

void MainWindow::finishInspectorEditing() {
    if (clipProperties_) clipProperties_->finishEditing();
    if (colorGrade_) colorGrade_->finishEditing();
}

bool MainWindow::hardwareDecodeEnabled() const {
    return hardwareDecodeAction_ && hardwareDecodeAction_->isChecked();
}

bool MainWindow::loadProjectPackage(const QString& path, bool showError) {
    finishInspectorEditing();
    QString error;
    if (showError && !confirmDiscardChanges()) return false;
    if (!session_->loadPackage(path, &error)) {
        if (showError) QMessageBox::critical(this, tr("Cannot Open Project"), error);
        return false;
    }
    updateProjectTitle();
    statusBar()->showMessage(tr("Loaded %1").arg(QDir::toNativeSeparators(path)), 3500);
    return true;
}

void MainWindow::setDuration(double seconds) {
    duration_ = std::max(0.0, seconds);
    if (sourceSlider_) sourceSlider_->setEnabled(sourcePreview_ && duration_ > 0.0);
}

void MainWindow::setFrameCount(qint64 frameCount) {
    frameCount_ = std::max<qint64>(0, frameCount);
    if (!sourcePreview_) timelineWidget_->setFrameCount(frameCount_);
}

void MainWindow::setCurrentTime(double seconds) {
    if (!sourcePreview_ && duration_ > 0.0 && frameCount_ > 0) {
        const double normalized = std::clamp(seconds / duration_, 0.0, 1.0);
        const qint64 frame = std::clamp<qint64>(
            static_cast<qint64>(std::llround(normalized * static_cast<double>(frameCount_))),
            0, frameCount_ - 1);
        timelineWidget_->setCurrentFrame(frame);
    }

    const int fps = sourcePreview_ && duration_ > 0 && frameCount_ > 0
        ? std::max(1, qRound(frameCount_ / duration_)) : timelineWidget_->framesPerSecond();
    const auto format = [fps](double value) {
        const auto frames = qRound64(std::max(0.0, value) * fps);
        return QString("%1:%2:%3:%4")
            .arg(frames / fps / 3600, 2, 10, QChar('0'))
            .arg(frames / fps / 60 % 60, 2, 10, QChar('0'))
            .arg(frames / fps % 60, 2, 10, QChar('0'))
            .arg(frames % fps, 2, 10, QChar('0'));
    };
    currentTimeLabel_->setText(format(seconds));
    durationLabel_->setText(format(duration_));
    if (sourcePreview_ && sourceSlider_ && !sourceSlider_->isSliderDown() && duration_ > 0.0) {
        const int position = std::clamp(
            static_cast<int>(std::llround(std::clamp(seconds / duration_, 0.0, 1.0) * 1000.0)),
            0, 1000);
        sourceSlider_->setValue(position);
    }
}

void MainWindow::setPlayingState(bool playing) {
    isPlaying_ = playing;
    playPauseAction_->setIcon(editor_icons::glyph(playing ? 0xe769 : 0xe768));
    playPauseAction_->setToolTip(playing ? tr("Pause") : tr("Play"));
    timelineWidget_->setPlaying(playing);
}

void MainWindow::setEffectGraphPath(const QString& path) {
    statusBar()->showMessage(tr("Effect graph: %1").arg(QFileInfo(path).fileName()), 3500);
}

void MainWindow::setEffectGraphError(const QString& message) {
    statusBar()->showMessage(tr("Effect graph failed: %1").arg(message), 6000);
}

void MainWindow::updateProjectTitle() {
    const auto& root = session_->editor().projectDir();
    const QString name = root.empty() ? tr("Untitled")
        : QFileInfo(QString::fromUtf8(root.c_str())).completeBaseName();
    setWindowTitle(name + "[*] - Heisenberg");
    static_cast<EditorMenuBar*>(menuBar())->setProjectTitle(name + (session_->isDirty() ? " *" : ""));
    setWindowModified(session_->isDirty());
    if (!sourcePreview_) updatePlayerCanvas();
}

bool MainWindow::saveProjectPackage(bool saveAs) {
    finishInspectorEditing();
    QString path = QString::fromUtf8(session_->editor().projectDir().c_str());
    if (saveAs || path.isEmpty()) {
        QFileDialog dialog(this, tr("Save Berg Project"),
            path.isEmpty() ? "Untitled.berg" : QFileInfo(path).path() + "/Copy.berg",
            tr("Berg Project (*.berg)"));
        dialog.setObjectName("saveProjectDialog");
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix("berg");
        if (dialog.exec() != QDialog::Accepted) return false;
        path = dialog.selectedFiles().value(0);
        if (path.isEmpty()) return false;
        if (!path.endsWith(".berg", Qt::CaseInsensitive)) path += ".berg";
    }
    QString error;
    if (!session_->savePackage(path, &error)) {
        QMessageBox::critical(this, tr("Cannot Save Project"), error);
        return false;
    }
    updateProjectTitle();
    statusBar()->showMessage(tr("Project saved: %1").arg(QDir::toNativeSeparators(path)), 4000);
    return true;
}

bool MainWindow::confirmDiscardChanges() {
    finishInspectorEditing();
    if (!session_->isDirty()) return true;
    const auto answer = QMessageBox::question(this, tr("Unsaved Project"),
        tr("Save your project changes?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Cancel) return false;
    if (answer == QMessageBox::Save) return saveProjectPackage();
    return true;
}

void MainWindow::updatePlayerCanvas() {
    QSize frameSize;
    if (!sourcePreview_) {
        playerTitle_->setText(tr("Player  ·  %1").arg(timelineWidget_->timelineName()));
        const auto* timeline = session_->editor().activeTimeline();
        frameSize = timeline ? QSize(timeline->width, timeline->height) : QSize(16, 9);
    } else if (const auto* entry = session_->editor().manifest().find(sourceMediaRef_.toStdString())) {
        if (entry->sourceWidth && entry->sourceHeight)
            frameSize = QSize(*entry->sourceWidth, *entry->sourceHeight);
    }
    canvas_->setFrameSize(frameSize);
}

void MainWindow::setSourcePreview(bool source, const QString& name) {
    playerTitle_->setText(tr("Player  ·  %1").arg(source ? name : timelineWidget_->timelineName()));
    playerTitle_->setToolTip(playerTitle_->text());
    sourcePreview_ = source;
    updatePlayerCanvas();
    sourceRangeControls_->setVisible(source);
    if (!source) {
        sourceMediaRef_.clear();
        sourceMarkingAvailable_ = false;
    }
    updateSourceRange();
    if (sourceSlider_) {
        sourceSlider_->setVisible(source);
        sourceSlider_->setEnabled(source && duration_ > 0.0);
        if (!source) sourceSlider_->setValue(0);
    }
    if (!source) showFileInfo(QString());
}

void MainWindow::setSourceMarking(const QString& mediaRef, bool available) {
    sourceMediaRef_ = mediaRef;
    updatePlayerCanvas();
    sourceMarkingAvailable_ = available;
    updateSourceRange();
}

void MainWindow::updateSourceRange() {
    const bool enabled = sourcePreview_ && sourceMarkingAvailable_ && !sourceMediaRef_.isEmpty();
    markInAction_->setEnabled(enabled);
    markOutAction_->setEnabled(enabled);
    const auto range = session_->sourceRange(sourceMediaRef_);
    clearRangeAction_->setEnabled(enabled && (range.inSeconds || range.outSeconds));
    const auto* media = session_->editor().manifest().find(sourceMediaRef_.toStdString());
    if (!sourcePreview_ || !media) {
        sourceRangeLabel_->setText(tr("Preview a media-pool item to mark a source range."));
        return;
    }
    const double in = range.inSeconds.value_or(0.0);
    const double out = range.outSeconds.value_or(media->duration);
    sourceRangeLabel_->setText(tr("In: %1 s   Out: %2 s   Range: %3 s")
        .arg(in, 0, 'f', 3).arg(out, 0, 'f', 3).arg(std::max(0.0, out - in), 0, 'f', 3));
    sourceRangeLabel_->setToolTip(tr("Out includes the marked frame; the displayed Out is its ending time. Marks apply to overwrite, insert and media drops."));
}

void MainWindow::showFileInfo(const QString& path) {
    const quint64 serial = ++probeSerial_;
    if (path.isEmpty()) {
        mediaInfo_->showTimelineHint();
        return;
    }
    mediaInfo_->showLoading(path);
    inspector_->setCurrentWidget(mediaInfo_);
    auto* watcher = new QFutureWatcher<heisenberg::ui::MediaInfoReport>(this);
    connect(watcher, &QFutureWatcher<heisenberg::ui::MediaInfoReport>::finished, this,
            [this, watcher, serial]() {
        const auto report = watcher->result();
        watcher->deleteLater();
        if (serial != probeSerial_) return;
        mediaInfo_->showProbe(report);
    });
    watcher->setFuture(QtConcurrent::run([path]() {
        const auto probe = heisenberg::mediainfo::probeFile(path.toUtf8().toStdString());
        return heisenberg::ui::presentProbe(probe, path);
    }));
}

namespace {
bool editInputFields(QWidget* parent, heisenberg::InputColorOverride& input) {
    QDialog dialog(parent);
    dialog.setObjectName("inputColorFields");
    dialog.setWindowTitle(QObject::tr("Source color metadata"));
    auto* form = new QFormLayout(&dialog);
    auto* hint = new QLabel(QObject::tr("Automatic uses frame metadata first, then stream defaults. An explicit input color space takes precedence over primaries and transfer."), &dialog);
    hint->setWordWrap(true);
    form->addRow(hint);
    auto field = [&](const QString& name, int value, int automatic, std::initializer_list<std::pair<const char*, int>> choices) {
        auto* box = new QComboBox(&dialog);
        box->addItem(QObject::tr("Automatic"), automatic);
        for (auto [label, id] : choices) box->addItem(QString::fromLatin1(label), id);
        if (box->findData(value) < 0) box->addItem(QObject::tr("Saved value %1").arg(value), value);
        box->setCurrentIndex(box->findData(value));
        form->addRow(name, box);
        return box;
    };
    auto* primaries = field(QObject::tr("Primaries"), input.primaries, AVCOL_PRI_UNSPECIFIED,
        {{"BT.709", AVCOL_PRI_BT709}, {"BT.2020", AVCOL_PRI_BT2020}, {"P3-D65", AVCOL_PRI_SMPTE432}});
    auto* transfer = field(QObject::tr("Transfer"), input.transfer, AVCOL_TRC_UNSPECIFIED,
        {{"BT.709", AVCOL_TRC_BT709}, {"sRGB", AVCOL_TRC_IEC61966_2_1}, {"PQ", AVCOL_TRC_SMPTE2084},
         {"HLG", AVCOL_TRC_ARIB_STD_B67}, {"Linear", AVCOL_TRC_LINEAR}});
    auto* matrix = field(QObject::tr("Matrix"), input.matrix, AVCOL_SPC_UNSPECIFIED,
        {{"BT.709", AVCOL_SPC_BT709}, {"BT.601", AVCOL_SPC_SMPTE170M}, {"BT.2020 NCL", AVCOL_SPC_BT2020_NCL}});
    auto* range = field(QObject::tr("Range"), input.range, AVCOL_RANGE_UNSPECIFIED,
        {{"Limited", AVCOL_RANGE_MPEG}, {"Full", AVCOL_RANGE_JPEG}});
    range->setObjectName("inputRange");
    auto* chroma = field(QObject::tr("Chroma location"), input.chroma, AVCHROMA_LOC_UNSPECIFIED,
        {{"Left", AVCHROMA_LOC_LEFT}, {"Center", AVCHROMA_LOC_CENTER}, {"Top left", AVCHROMA_LOC_TOPLEFT},
         {"Top", AVCHROMA_LOC_TOP}, {"Bottom left", AVCHROMA_LOC_BOTTOMLEFT}, {"Bottom", AVCHROMA_LOC_BOTTOM}});
    using Reference = heisenberg::InputReference;
    auto* reference = field(QObject::tr("Reference"), int(input.reference), int(Reference::Auto),
        {{"Display", int(Reference::Display)}, {"Scene", int(Reference::Scene)}});
    reference->setObjectName("inputReference");
    auto* exposure = new QDoubleSpinBox(&dialog);
    exposure->setObjectName("inputExposure");
    exposure->setRange(-16, 16);
    exposure->setSingleStep(0.25);
    exposure->setValue(input.exposureStops);
    form->addRow(QObject::tr("Exposure (stops)"), exposure);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return false;
    input = {static_cast<AVColorPrimaries>(primaries->currentData().toInt()),
             static_cast<AVColorTransferCharacteristic>(transfer->currentData().toInt()),
             static_cast<AVColorSpace>(matrix->currentData().toInt()),
             static_cast<AVColorRange>(range->currentData().toInt()),
             static_cast<AVChromaLocation>(chroma->currentData().toInt()),
             static_cast<Reference>(reference->currentData().toInt()), exposure->value()};
    return true;
}
}

void MainWindow::editTitle(bool subtitle, bool edit) {
    finishInspectorEditing();
    timelineWidget_->cancelInteraction();
    const auto* timeline = session_->editor().activeTimeline();
    if (!timeline) return;
    const auto id = edit ? timelineWidget_->selectedClipId() : QString{};
    const auto* clip = edit ? timeline->clipById(id.toStdString()) : nullptr;
    if (edit && (!clip || !heisenberg::isTitle(clip->mediaType))) {
        showError(tr("Select a title or subtitle to edit."));
        return;
    }
    if (clip) subtitle = clip->mediaType == heisenberg::ClipType::Subtitle;
    auto style = clip && clip->textStyle ? *clip->textStyle : heisenberg::JsonValue::object();
    QDialog dialog(this);
    dialog.setObjectName("titleDialog");
    dialog.setWindowTitle(subtitle ? tr("Subtitle") : tr("Title"));
    dialog.resize(440, 340);
    auto* form = new QFormLayout(&dialog);
    auto* text = new QPlainTextEdit(&dialog);
    text->setObjectName("titleText");
    if (clip && clip->textContent) text->setPlainText(QString::fromStdString(*clip->textContent));
    form->addRow(tr("Text"), text);
    auto* font = new QFontComboBox(&dialog);
    font->setCurrentFont(QFont(QString::fromStdString(style.value("fontFamily", std::string("Microsoft YaHei UI")))));
    form->addRow(tr("Font"), font);
    auto* size = new QSpinBox(&dialog);
    size->setObjectName("titleSize");
    size->setRange(1, 16384);
    size->setValue(style.value("fontSize", int(std::round(timeline->height * (subtitle ? .065 : .1)))));
    form->addRow(tr("Size (px)"), size);
    auto* color = new QPushButton(QString::fromStdString(style.value("color", std::string("#FFFFFF"))), &dialog);
    color->setObjectName("titleColor");
    connect(color, &QPushButton::clicked, &dialog, [color, &dialog] {
        const auto value = QColorDialog::getColor(QColor(color->text()), &dialog);
        if (value.isValid()) color->setText(value.name().toUpper());
    });
    form->addRow(tr("Color (sRGB)"), color);
    auto* duration = new QDoubleSpinBox(&dialog);
    duration->setObjectName("titleDuration");
    duration->setRange(1. / timeline->fps, 86400);
    duration->setDecimals(3);
    duration->setValue(clip ? double(clip->durationFrames) / timeline->fps : 5);
    duration->setEnabled(!edit);
    form->addRow(tr("Duration (s)"), duration);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    style["fontFamily"] = font->currentFont().family().toStdString();
    style["fontSize"] = size->value();
    style["color"] = color->text().toStdString();
    const auto result = session_->setTitle(id, text->toPlainText(), subtitle, timelineWidget_->currentFrame(),
                                            std::max<qint64>(1, std::llround(duration->value() * timeline->fps)), std::move(style));
    if (!result.changed() && !result.message.empty()) showError(QString::fromStdString(result.message));
}

void MainWindow::editPlayback() {
    finishInspectorEditing();
    const auto id = timelineWidget_->selectedClipId();
    const auto* timeline = session_->editor().activeTimeline();
    const auto* clip = timeline ? timeline->clipById(id.toStdString()) : nullptr;
    if (!clip || heisenberg::isGraphic(clip->mediaType)) {
        showError(tr("Select a video or audio clip."));
        return;
    }
    QDialog dialog(this);
    dialog.setObjectName("playbackDialog");
    dialog.setWindowTitle(tr("Speed and Reverse"));
    auto* form = new QFormLayout(&dialog);
    auto* speed = new QDoubleSpinBox(&dialog);
    speed->setObjectName("playbackSpeed");
    speed->setRange(0.01, 100);
    speed->setSingleStep(0.25);
    speed->setValue(clip->speed);
    form->addRow(tr("Speed (×)"), speed);
    auto* reverse = new QCheckBox(tr("Reverse"), &dialog);
    reverse->setObjectName("reverseClip");
    reverse->setChecked(clip->reverse);
    form->addRow(reverse);
    auto* blend = new QCheckBox(tr("Blend adjacent frames in linear light"), &dialog);
    blend->setObjectName("blendFrames");
    blend->setChecked(clip->blendFrames);
    blend->setEnabled(clip->mediaType == heisenberg::ClipType::Video);
    form->addRow(blend);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    const auto result = session_->setPlayback(id, speed->value(), reverse->isChecked(), blend->isChecked());
    if (!result.changed() && !result.message.empty()) showError(QString::fromStdString(result.message));
}

void MainWindow::showColorSettings() {
    finishInspectorEditing();
    auto settings = session_->editor().project().colorSettings;
    QDialog dialog(this);
    dialog.setObjectName("colorSettingsDialog");
    dialog.setWindowTitle(tr("Color Settings"));
    dialog.resize(760, 420);
    auto* form = new QFormLayout(&dialog);
    const auto outputText = [](const heisenberg::OutputSelection& selection) {
        return QString::fromUtf8(selection.display.c_str()) + " / " + QString::fromUtf8(selection.view.c_str());
    };
    auto* config = new QLabel(QString::fromUtf8(settings.configId.c_str()), &dialog);
    config->setWordWrap(true); form->addRow(tr("Configuration"), config);
    auto* mode = new QComboBox(&dialog);
    mode->setObjectName("colorMode");
    mode->addItem(tr("Managed video (SDR)"), QStringLiteral("sdr"));
    mode->addItem(tr("ACES rendering"), QStringLiteral("aces"));
    mode->addItem(tr("Managed video (HDR)"), QStringLiteral("hdr"));
    mode->addItem(tr("Legacy SDR (v2)"), QStringLiteral("v2"));
    const auto originalSettings = settings;
    const bool supported = heisenberg::supportedColorSettings(settings);
    const bool legacy = supported && settings.inputPolicyVersion == 1;
    const auto matchesOutputs = [&](const char* view) {
        return settings.previewOutput == heisenberg::OutputSelection{"sRGB - Display", view} &&
            settings.exportOutput == heisenberg::OutputSelection{"Rec.1886 Rec.709 - Display", view};
    };
    if (legacy) {
        mode->addItem(tr("Legacy ACES (policy v1; preserved)"), QStringLiteral("legacy"));
        mode->setCurrentIndex(mode->count() - 1);
    } else if (supported && matchesOutputs("Un-tone-mapped")) {
        mode->setCurrentIndex(!settings.managedVideo() ? 3 :
            settings.video.mode == heisenberg::ProjectMode::Hdr ? 2 : 0);
    } else if (supported && matchesOutputs("ACES 2.0 - SDR 100 nits (Rec.709)")) {
        mode->setCurrentIndex(1);
    } else {
        mode->addItem(tr("Preserved saved settings"), QStringLiteral("preserved"));
        mode->setCurrentIndex(mode->count() - 1);
    }
    const int initialMode = mode->currentIndex();
    mode->setEnabled(supported);
    form->addRow(tr("Color mode"), mode);
    auto* white = new QDoubleSpinBox(&dialog);
    white->setObjectName("hdrReferenceWhite");
    white->setRange(80,10000); white->setValue(settings.video.referenceWhite);
    form->addRow(tr("Graphics white (nit)"), white);
    auto* peak = new QDoubleSpinBox(&dialog);
    peak->setObjectName("hdrPeak");
    peak->setRange(80,10000); peak->setValue(settings.video.peakNits);
    form->addRow(tr("PQ peak (nit)"),peak);
    auto* standard = new QComboBox(&dialog);
    standard->addItems({"PQ","HLG (1000 nit, γ 1.2)"});
    standard->setCurrentIndex(settings.video.standard == heisenberg::HdrStandard::Pq ? 0 : 1);
    form->addRow(tr("Default HDR export"),standard);
    auto* curve = new QComboBox(&dialog);
    curve->addItems({"Spline","BT.2390"});
    curve->setCurrentIndex(settings.video.curve == heisenberg::ToneCurve::Spline ? 0 : 1);
    form->addRow(tr("Tone mapping"),curve);
    auto* summary = new QLabel(&dialog);
    summary->setObjectName("colorModeSummary");
    summary->setWordWrap(true); form->addRow(summary);
    auto* preview = new QLabel(outputText(settings.previewOutput), &dialog);
    preview->setObjectName("previewColorOutput");
    auto* exportOutput = new QLabel(outputText(settings.exportOutput), &dialog);
    exportOutput->setObjectName("exportColorOutput");
    form->addRow(tr("Preview output"), preview);
    form->addRow(tr("Export output (SDR)"), exportOutput);
    auto* hint = new QLabel(tr("Working space: ACEScg. Input overrides apply to all clips using that media. Choose the input explicitly for camera or Log footage."), &dialog);
    hint->setWordWrap(true); form->addRow(hint);
    const auto assets = session_->editor().assets();
    auto* table = new QTableWidget(static_cast<int>(assets.size()), 3, &dialog);
    table->setObjectName("inputColorSpaces");
    table->setHorizontalHeaderLabels({tr("Media"), tr("Input color space"), tr("Source metadata")});
    auto overrides = settings.video.inputs;
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    std::vector<QComboBox*> inputs;
    const auto spaces = heisenberg::renderer::color::ColorConfiguration{}.colorSpaces();
    for (size_t i = 0; i < assets.size(); ++i) {
        auto* item = new QTableWidgetItem(QString::fromUtf8(assets[i].name.c_str()));
        item->setFlags(item->flags() & ~Qt::ItemIsEditable); table->setItem(static_cast<int>(i), 0, item);
        auto* combo = new QComboBox(table);
        combo->setObjectName(QString("inputSpace_%1").arg(QString::fromStdString(assets[i].id)));
        combo->addItem(tr("Automatic (policy v%1)").arg(settings.inputPolicyVersion), QString());
        for (const char* space : {"Rec.2100-PQ - Display", "Rec.2100-HLG - Display", "sRGB - Display", "sRGB Encoded Rec.709 (sRGB)", "Rec.1886 Rec.709 - Display", "Camera Rec.709", "ACEScg", "ACES2065-1", "Raw"})
            combo->addItem(QString::fromLatin1(space), QString::fromLatin1(space));
        for (const auto& space : spaces) {
            const auto name = QString::fromStdString(space);
            if (combo->findData(name) < 0) combo->addItem(name, name);
        }
        const auto found = settings.inputColorSpaces.find(assets[i].id);
        if (found != settings.inputColorSpaces.end()) {
            const QString value = QString::fromUtf8(found->second.c_str());
            int index = combo->findData(value);
            if (index < 0) { combo->addItem(tr("Preserved: %1").arg(value), value); index = combo->count() - 1; }
            combo->setCurrentIndex(index);
        }
        if (!heisenberg::isVisual(assets[i].type)) combo->setEnabled(false);
        table->setCellWidget(static_cast<int>(i), 1, combo); inputs.push_back(combo);
        if (heisenberg::isVisual(assets[i].type)) {
            const auto id = assets[i].id;
            auto* fields = new QPushButton(overrides.contains(id) ? tr("Overridden…") : tr("Automatic…"), table);
            fields->setObjectName("editSourceMetadata");
            table->setCellWidget(static_cast<int>(i), 2, fields);
            connect(fields, &QPushButton::clicked, &dialog, [&, fields, id] {
                auto value = overrides.contains(id) ? overrides.at(id) : heisenberg::InputColorOverride{};
                if (!editInputFields(&dialog, value)) return;
                if (value == heisenberg::InputColorOverride{}) overrides.erase(id);
                else overrides[id] = value;
                fields->setText(overrides.contains(id) ? tr("Overridden…") : tr("Automatic…"));
            });
        }
    }
    form->addRow(table);
    const auto updateMode = [&]() {
        const auto selected = mode->currentData().toString();
        const bool hdr = selected == "hdr";
        const bool managed = hdr || selected == "sdr";
        table->setColumnHidden(2, !managed);
        white->setEnabled(hdr); peak->setEnabled(managed);
        standard->setEnabled(hdr); curve->setEnabled(managed);
        if (mode->currentIndex() == initialMode) {
            settings = originalSettings;
        } else if (managed || selected == "aces" || selected == "v2") {
            settings.inputPolicyVersion = 2;
            settings.semanticsVersion = managed ? 3 : 2;
            settings.video = managed ? originalSettings.video : heisenberg::VideoColorSettings{};
            settings.video.mode = hdr ? heisenberg::ProjectMode::Hdr : heisenberg::ProjectMode::Sdr;
            const char* view = selected == "aces" ? "ACES 2.0 - SDR 100 nits (Rec.709)" : "Un-tone-mapped";
            settings.previewOutput = {"sRGB - Display", view};
            settings.exportOutput = {"Rec.1886 Rec.709 - Display", view};
        } else {
            settings = originalSettings;
        }
        summary->setText(!supported ? tr("Unsupported saved color settings are preserved and cannot be executed.") :
            settings.inputPolicyVersion == 1 ? tr("Legacy ACES: saved policy v1 / semantics v1. Choose a new mode to upgrade explicitly.") :
            selected == QStringLiteral("preserved") ? tr("Saved output selections are preserved. Choose a mode to replace them explicitly.") :
            managed ? tr("Managed video v3. Preview and export share the same linear composite. Monitor mode is independent of delivery.") :
            selected == QStringLiteral("aces") ? tr("ACES rendering: finished SDR input policy v2 / semantics v2, with the ACES output view.") :
            tr("Ordinary SDR: code-preserving preview for finished Rec.709 video, without extra display-gamma conversion or tone mapping."));
        preview->setText(outputText(settings.previewOutput));
        exportOutput->setText(outputText(settings.exportOutput));
        for (auto* input : inputs)
            input->setItemText(0, tr("Automatic (policy v%1)").arg(settings.inputPolicyVersion));
    };
    connect(mode, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, [&](int) { updateMode(); });
    updateMode();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    for (size_t i = 0; i < assets.size(); ++i) {
        if (!inputs[i]->isEnabled()) continue;
        const auto value = inputs[i]->currentData().toString().toUtf8().toStdString();
        if (value.empty()) settings.inputColorSpaces.erase(assets[i].id);
        else settings.inputColorSpaces[assets[i].id] = value;
    }
    if (settings.managedVideo() && curve->isEnabled()) {
        settings.video.inputs = std::move(overrides);
        if (white->isEnabled() && white->value() != originalSettings.video.referenceWhite) settings.video.referenceWhite = white->value();
        if (peak->value() != originalSettings.video.peakNits) settings.video.peakNits = peak->value();
        settings.video.standard = standard->currentIndex() ? heisenberg::HdrStandard::Hlg : heisenberg::HdrStandard::Pq;
        settings.video.curve = curve->currentIndex() ? heisenberg::ToneCurve::Bt2390 : heisenberg::ToneCurve::Spline;
    }
    const auto result = session_->setColorSettings(settings);
    if (!result.changed() && !result.message.empty()) showError(QString::fromUtf8(result.message.c_str()));
}

void MainWindow::showError(const QString& message) {
    statusBar()->showMessage(message, 10000);
    statusBar()->setToolTip(message);
}
