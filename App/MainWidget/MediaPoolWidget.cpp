#include "MediaPoolWidget.hpp"
#include "Backend/EditorSession.hpp"

#include "EditorIcons.hpp"
#include <QButtonGroup>
#include <QToolButton>
#include <QApplication>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace {
constexpr int kRefRole = Qt::UserRole;
constexpr int kDetailsRole = Qt::UserRole + 1;
constexpr int kOfflineRole = Qt::UserRole + 2;
constexpr int kSupportedRole = Qt::UserRole + 3;
constexpr int kTypeRole = Qt::UserRole + 4;

class MediaTileDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override {
        return {136, 104};
    }
    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRect tile = option.rect.adjusted(5, 4, -5, -4);
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const bool offline = index.data(kOfflineRole).toBool();
        const QRect imageRect(tile.left(), tile.top(), tile.width(), 70);
        QPainterPath clip;
        clip.addRoundedRect(imageRect, 6, 6);
        painter->save();
        painter->setClipPath(clip, Qt::IntersectClip);
        painter->fillRect(imageRect, QColor("#151515"));
        const QIcon icon = qvariant_cast<QIcon>(index.data(Qt::DecorationRole));
        if (!icon.isNull()) icon.paint(painter, imageRect, Qt::AlignCenter);
        else {
            painter->setPen(QColor(offline ? "#ff8585" : "#b0b0b0"));
            painter->drawText(imageRect, Qt::AlignCenter,
                              offline ? tr("OFFLINE") : index.data(kTypeRole).toString());
        }
        QFont titleFont = option.font;
        titleFont.setPixelSize(10);
        painter->setFont(titleFont);
        const auto details = index.data(kDetailsRole).toString();
        const QRect badge = imageRect.adjusted(0, 51, 0, 0);
        painter->fillRect(badge, QColor(0, 0, 0, 144));
        painter->setPen(Qt::white);
        painter->drawText(badge.adjusted(4, 0, -4, 0), Qt::AlignCenter,
                          painter->fontMetrics().elidedText(details, Qt::ElideRight, badge.width()-8));
        painter->restore();
        if (selected || option.state.testFlag(QStyle::State_MouseOver)) {
            painter->setPen(QPen(QColor(selected ? "#00d3da" : "#909090"), 2));
            painter->drawPath(clip);
        }
        titleFont.setPixelSize(11);
        painter->setFont(titleFont);
        painter->setPen(QColor(selected ? "#00d3da" : "#dddddd"));
        painter->drawText(tile.adjusted(1, 73, -1, 0), Qt::AlignVCenter,
            painter->fontMetrics().elidedText(index.data(Qt::DisplayRole).toString(),
                                               Qt::ElideMiddle, tile.width() - 2));
        painter->restore();
    }
};
}

MediaListWidget::MediaListWidget(heisenberg::ui::EditorSession* session, QWidget* parent)
    : QListWidget(parent), session_(session) {
    setViewMode(QListView::IconMode);
    setResizeMode(QListView::Adjust);
    setMovement(QListView::Static);
    setGridSize(QSize(136, 104));
    setSelectionMode(QAbstractItemView::SingleSelection);
    setDragDropMode(QAbstractItemView::DragDrop);
    setDefaultDropAction(Qt::CopyAction);
    setDragEnabled(true);
    setAcceptDrops(true);
    setDropIndicatorShown(false);
    setItemDelegate(new MediaTileDelegate(this));
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setObjectName("mediaList");
}

QStringList MediaListWidget::mimeTypes() const {
    return {heisenberg::ui::kMediaMimeType};
}
Qt::DropActions MediaListWidget::supportedDropActions() const {
    return Qt::CopyAction;
}

QMimeData* MediaListWidget::mimeData(const QList<QListWidgetItem*>& items) const {
    auto* mime = new QMimeData;
    if (items.isEmpty() || !items.front()->data(kSupportedRole).toBool() ||
        items.front()->data(kOfflineRole).toBool()) return mime;
    const QJsonObject payload{{"session", session_->token()},
        {"mediaRef", items.front()->data(kRefRole).toString()}};
    mime->setData(heisenberg::ui::kMediaMimeType, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    return mime;
}

void MediaListWidget::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
    else event->ignore();
}

void MediaListWidget::dragMoveEvent(QDragMoveEvent* event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
    else event->ignore();
}

void MediaListWidget::dropEvent(QDropEvent* event) {
    if (!event->mimeData()->hasUrls()) { event->ignore(); return; }
    QStringList files;
    for (const auto& url : event->mimeData()->urls())
        if (url.isLocalFile()) files << url.toLocalFile();
    if (!files.isEmpty()) { emit filesDropped(files); event->acceptProposedAction(); }
    else event->ignore();
}

MediaPoolWidget::MediaPoolWidget(heisenberg::ui::EditorSession* session, QWidget* parent)
    : QWidget(parent), session_(session) {
    setObjectName("mediaPool");
    setMinimumWidth(250);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto* header = new QWidget(this);
    header->setObjectName("mediaHeader");
    header->setFixedHeight(42);
    auto* tabs = new QHBoxLayout(header);
    tabs->setContentsMargins(6, 1, 6, 1);
    category_ = new QButtonGroup(this);
    category_->setObjectName("mediaCategory");
    auto category = [&](QString label, char16_t icon, int id) {
        auto* button = new QToolButton(header);
        button->setText(label);
        button->setIcon(editor_icons::glyph(icon));
        button->setIconSize(QSize(18, 18));
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setCheckable(true);
        button->setFixedSize(56, 40);
        category_->addButton(button, id);
        tabs->addWidget(button);
    };
    category(tr("Media"), 0xe8b7, 0);
    category(tr("Video"), 0xe8b2, 1);
    category(tr("Audio"), 0xe8d6, 2);
    category_->button(0)->setChecked(true);
    tabs->addStretch();
    outer->addWidget(header);
    auto* body = new QHBoxLayout;
    body->setSpacing(0);
    outer->addLayout(body, 1);
    auto* rail = new QWidget(this);
    rail->setObjectName("mediaRail");
    rail->setFixedWidth(82);
    auto* filters = new QVBoxLayout(rail);
    filters->setContentsMargins(6, 12, 6, 6);
    filters->setSpacing(5);
    usage_ = new QButtonGroup(this);
    usage_->setObjectName("mediaUsage");
    for (const auto& text : {tr("All"), tr("Used"), tr("Unused")}) {
        auto* button = new QPushButton(text, rail);
        button->setCheckable(true);
        usage_->addButton(button, usage_->buttons().size());
        filters->addWidget(button);
    }
    usage_->button(0)->setChecked(true);
    filters->addStretch();
    body->addWidget(rail);
    auto* layout = new QVBoxLayout;
    layout->setContentsMargins(6, 11, 6, 9);
    layout->setSpacing(6);
    body->addLayout(layout, 1);
    auto* actions = new QHBoxLayout;
    auto* importButton = new QPushButton(editor_icons::glyph(0xe710), tr("Import"), this);
    importButton->setObjectName("importMedia");
    actions->addWidget(importButton);
    search_ = new QLineEdit(this);
    search_->setObjectName("mediaSearch");
    search_->setPlaceholderText(tr("Search files"));
    search_->setClearButtonEnabled(true);
    search_->setMinimumWidth(42);
    actions->addWidget(search_, 1);
    layout->addLayout(actions);
    count_ = new QLabel(this);
    count_->setStyleSheet("color: #aaa; font-size: 11px;");
    layout->addWidget(count_);
    list_ = new MediaListWidget(session, this);
    list_->setMouseTracking(true);
    layout->addWidget(list_, 1);
    empty_ = new QLabel(list_->viewport());
    empty_->setAttribute(Qt::WA_TransparentForMouseEvents);
    empty_->setAlignment(Qt::AlignCenter);
    empty_->setWordWrap(true);
    empty_->setStyleSheet("color: #aaa; padding: 8px;");
    auto* emptyLayout = new QVBoxLayout(list_->viewport());
    emptyLayout->addWidget(empty_);
    auto* place = new QHBoxLayout;
    auto* addButton = new QPushButton(tr("Overwrite"), this);
    addButton->setToolTip(tr("Overwrite at playhead"));
    addButton->setObjectName("addSelectedMedia");
    addButton->setEnabled(false);
    place->addWidget(addButton);
    auto* insertButton = new QPushButton(tr("Insert"), this);
    insertButton->setObjectName("insertSelectedMedia");
    insertButton->setToolTip(tr("Insert at playhead"));
    insertButton->setEnabled(false);
    place->addWidget(insertButton);
    layout->addLayout(place);
    setStyleSheet(R"(
        QPushButton { padding: 5px 6px; }
        QWidget#mediaHeader QToolButton { font-size: 11px; padding: 1px; }
        QWidget#mediaHeader QToolButton:checked { color: #00d3da; background: transparent; }
        QWidget#mediaRail { border-right: 1px solid #161616; }
        QWidget#mediaRail QPushButton { text-align: left; background: transparent; }
        QWidget#mediaRail QPushButton:hover { background: #333; }
        QWidget#mediaRail QPushButton:checked { background: #3b3b3b; color: #00d3da; }
    )");
    connect(category_, &QButtonGroup::idClicked, this, &MediaPoolWidget::filterMedia);
    connect(usage_, &QButtonGroup::idClicked, this, &MediaPoolWidget::filterMedia);
    connect(session, &heisenberg::ui::EditorSession::timelineChanged, this, &MediaPoolWidget::filterMedia);

    thumbnailProcess_ = new QProcess(this);
    thumbnailTimer_ = new QTimer(this);
    thumbnailTimer_->setSingleShot(true);
    connect(thumbnailProcess_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        finishThumbnail(code == 0 && status == QProcess::NormalExit);
    });
    connect(thumbnailProcess_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finishThumbnail(false);
    });
    connect(thumbnailTimer_, &QTimer::timeout, this, [this]() { thumbnailProcess_->kill(); });
    connect(importButton, &QPushButton::clicked, this, &MediaPoolWidget::chooseFiles);
    connect(list_, &MediaListWidget::filesDropped, this, &MediaPoolWidget::importFiles);
    connect(search_, &QLineEdit::textChanged, this, &MediaPoolWidget::filterMedia);
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (item->data(kOfflineRole).toBool()) emit importFailed(tr("This media is offline."));
        else if (!item->data(kSupportedRole).toBool()) emit importFailed(tr("Preview supports video and audio media."));
        else emit previewRequested(item->data(kRefRole).toString());
    });
    connect(addButton, &QPushButton::clicked, this, [this]() {
        if (!selectedMedia().isEmpty()) emit placeRequested(selectedMedia());
    });
    connect(insertButton, &QPushButton::clicked, this, [this]() {
        if (!selectedMedia().isEmpty()) emit insertRequested(selectedMedia());
    });
    connect(list_, &QListWidget::itemSelectionChanged, this, [this, addButton, insertButton]() {
        const bool selected = !selectedMedia().isEmpty();
        addButton->setEnabled(selected);
        insertButton->setEnabled(selected);
    });
    connect(session, &heisenberg::ui::EditorSession::mediaChanged, this, &MediaPoolWidget::refreshMedia);
    connect(session, &heisenberg::ui::EditorSession::projectChanged, this, [this]() {
        thumbnailQueue_.clear();
        thumbnailId_.clear();
        thumbnailTimer_->stop();
        thumbnailProcess_->kill();
        thumbnailProcess_->waitForFinished(1000);
        attemptedThumbnails_.clear();
        thumbnails_.clear();
        category_->button(0)->setChecked(true);
        usage_->button(0)->setChecked(true);
        search_->clear();
        filterMedia();
    });
    refreshMedia();
}

MediaPoolWidget::~MediaPoolWidget() {
    thumbnailProcess_->disconnect(this);
    thumbnailProcess_->kill();
    thumbnailProcess_->waitForFinished(1000);
}

QString MediaPoolWidget::selectedMedia() const {
    const auto* item = list_->currentItem();
    if (!item || item->isHidden() || !item->data(kSupportedRole).toBool() || item->data(kOfflineRole).toBool()) return {};
    return item->data(kRefRole).toString();
}

void MediaPoolWidget::chooseFiles() {
    const auto files = QFileDialog::getOpenFileNames(this, tr("Import Media"), QString(),
        tr("Media Files (*.mp4 *.mkv *.avi *.mov *.webm *.m4v *.mts *.m2ts *.mp3 *.wav *.aac *.m4a *.flac *.ogg *.png *.jpg *.jpeg *.webp *.bmp *.tif *.tiff *.exr);;"
           "Video Files (*.mp4 *.mkv *.avi *.mov *.webm *.m4v *.mts *.m2ts);;"
           "Audio Files (*.mp3 *.wav *.aac *.m4a *.flac *.ogg);;All Files (*)"));
    if (!files.isEmpty()) importFiles(files);
}

void MediaPoolWidget::importFiles(const QStringList& paths) {
    const auto errors = session_->importFiles(paths);
    if (!errors.isEmpty()) emit importFailed(errors.join('\n'));
}

void MediaPoolWidget::refreshMedia() {
    const QString selected = selectedMedia();
    list_->clear();
    const auto assets = session_->editor().assets();
    for (const auto& asset : assets) {
        const QString id = QString::fromUtf8(asset.id.c_str());
        const QString path = QString::fromUtf8(asset.path.c_str());
        const auto* entry = session_->editor().manifest().find(asset.id);
        auto* item = new QListWidgetItem(QString::fromUtf8(asset.name.c_str()), list_);
        item->setData(kRefRole, id);
        item->setData(kOfflineRole, asset.missing);
        const bool supported = heisenberg::isVisual(asset.type) || asset.type == heisenberg::ClipType::Audio;
        item->setData(kSupportedRole, supported);
        item->setData(kTypeRole, QString::fromUtf8(heisenberg::toString(asset.type)).toUpper());
        QString detail = asset.missing ? tr("Offline") : tr("%1 s").arg(asset.duration, 0, 'f', 2);
        if (asset.type == heisenberg::ClipType::Audio) detail = tr("Audio  %1").arg(detail);
        if (entry && entry->sourceWidth && entry->sourceHeight)
            detail += QString("  %1 x %2").arg(*entry->sourceWidth).arg(*entry->sourceHeight);
        if (!supported) detail += tr("  Preview unavailable");
        item->setData(kDetailsRole, detail);
        item->setToolTip(item->text() + '\n' + detail + '\n' + QDir::toNativeSeparators(path));
        if (asset.missing || !supported)
            item->setFlags(item->flags() & ~Qt::ItemIsDragEnabled);
        if (thumbnails_.contains(id)) item->setIcon(QIcon(thumbnails_.value(id)));
        else if (!asset.missing && heisenberg::isVisual(asset.type) && !attemptedThumbnails_.contains(id)) {
            attemptedThumbnails_.insert(id);
            thumbnailQueue_.enqueue({id, path});
        }
        if (id == selected) list_->setCurrentItem(item);
    }
    filterMedia();
    startNextThumbnail();
}

void MediaPoolWidget::filterMedia() {
    QSet<QString> used;
    if (const auto* timeline = session_->editor().activeTimeline(); timeline && usage_->checkedId() != 0)
        for (const auto& track : timeline->tracks)
            for (const auto& clip : track.clips) used.insert(QString::fromStdString(clip.mediaRef));
    int visible = 0;
    for (int i = 0; i < list_->count(); ++i) {
        auto* item = list_->item(i);
        const auto type = item->data(kTypeRole).toString();
        const bool inTimeline = used.contains(item->data(kRefRole).toString());
        const bool match = (category_->checkedId() == 0 || type == (category_->checkedId() == 1 ? "VIDEO" : "AUDIO"))
            && (usage_->checkedId() == 0 || inTimeline == (usage_->checkedId() == 1))
            && item->text().contains(search_->text(), Qt::CaseInsensitive);
        item->setHidden(!match);
        if (match) ++visible;
    }
    empty_->setText(list_->count() ? tr("No matching media") : tr("Import or drop media here"));
    empty_->setVisible(visible == 0);
    if (list_->currentItem() && list_->currentItem()->isHidden()) list_->setCurrentRow(-1);
    count_->setText(tr("%1 of %2 assets").arg(visible).arg(list_->count()));
}

void MediaPoolWidget::startNextThumbnail() {
    if (!thumbnailId_.isEmpty() || thumbnailQueue_.isEmpty()) return;
    const auto job = thumbnailQueue_.dequeue();
    thumbnailId_ = job.first;
    thumbnailProcess_->setProgram(QCoreApplication::applicationDirPath() + "/ffmpeg.exe");
    thumbnailProcess_->setArguments({"-hide_banner", "-loglevel", "error", "-i", job.second,
        "-map", "0:v:0", "-frames:v", "1", "-vf",
        "scale=272:144:force_original_aspect_ratio=decrease,pad=272:144:(ow-iw)/2:(oh-ih)/2",
        "-threads", "1", "-f", "image2pipe", "-vcodec", "png", "pipe:1"});
    thumbnailTimer_->start(15000);
    thumbnailProcess_->start();
}

void MediaPoolWidget::finishThumbnail(bool success) {
    thumbnailTimer_->stop();
    QPixmap thumbnail;
    const QByteArray bytes = thumbnailProcess_->readAllStandardOutput();
    thumbnailProcess_->readAllStandardError();
    if (success && !thumbnailId_.isEmpty() && thumbnail.loadFromData(bytes, "PNG")) {
        thumbnails_.insert(thumbnailId_, thumbnail);
        emit thumbnailReady(thumbnailId_, thumbnail);
        for (int i = 0; i < list_->count(); ++i)
            if (list_->item(i)->data(kRefRole).toString() == thumbnailId_)
                list_->item(i)->setIcon(QIcon(thumbnail));
    }
    thumbnailId_.clear();
    QTimer::singleShot(0, this, &MediaPoolWidget::startNextThumbnail);
}
