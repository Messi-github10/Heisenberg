#include <RenderEngine/ColorManagement/Output/OutputTransform.hpp>
#include "QtExportController.hpp"
#include "EditorSession.hpp"
#include "PlayerController.hpp"

#include <QComboBox>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QProgressBar>
#include <QVBoxLayout>
#include <QRegularExpressionValidator>
#include <cmath>
#include <QPushButton>
#include <QSpinBox>
#include <QHBoxLayout>
#include <algorithm>

namespace heisenberg::ui {
QtExportController::QtExportController(EditorSession* session, PlayerController* player, QObject* parent)
    : QObject(parent), session_(session), player_(player) {
    // The worker is joined before QObject destruction. Queued functors are bound
    // to this QObject and independently guarded for an explicit early shutdown.
    engine_.onProgress = [this, alive = alive_](const ExportProgress& value) {
        if (!alive->load()) return;
        QMetaObject::invokeMethod(this, [this, alive, value]() {
            if (!alive->load() || value.sessionId != activeSession_) return;
            if (progressDialog_) {
                progressBar_->setValue(static_cast<int>(std::clamp(value.fraction, 0.0, 1.0) * 1000));
                const bool paused = value.state == ExportState::Paused;
                pause_->setEnabled(paused || value.state == ExportState::Running);
                pause_->setText(paused ? tr("Resume") : tr("Pause"));
                QString label;
                switch (value.state) {
                case ExportState::Preparing: label = tr("Preparing export…"); break;
                case ExportState::Paused: label = tr("Paused"); break;
                case ExportState::Draining: label = tr("Finishing encoding…"); break;
                case ExportState::Finalizing: label = tr("Closing output…"); break;
                case ExportState::Committing: label = tr("Saving file…"); break;
                case ExportState::Running:
                    label = value.totalFrames ?
                        tr("%1 / %2 frames").arg(value.completedFrames).arg(value.totalFrames) :
                        tr("%1 / %2 samples").arg(value.completedSamples).arg(value.totalSamples);
                    if (value.passes > 1) label.prepend(tr("Pass %1 of %2 · ").arg(value.pass).arg(value.passes));
                    if (value.etaSeconds) label += tr(" · About %1 s left").arg(std::ceil(*value.etaSeconds));
                    break;
                default: break;
                }
                if (!label.isEmpty()) status_->setText(label);
            }
            emit progressChanged(value.fraction);
        }, Qt::QueuedConnection);
    };
    engine_.onFinished = [this, alive = alive_](const ExportResult& result) {
        if (!alive->load()) return;
        QMetaObject::invokeMethod(this, [this, alive, result]() {
            if (!alive->load() || result.statistics.sessionId != activeSession_) return;
            if (progressDialog_) { progressDialog_->accept(); progressDialog_->deleteLater(); progressDialog_ = nullptr; }
            QString message;
            if (result.succeeded()) message = tr("Export complete: %1").arg(QString::fromUtf8(result.outputPath.c_str()));
            else if (result.state == ExportState::Cancelled) message = tr("Export cancelled.");
            else message = tr("Export failed (%1): %2").arg(QString::fromUtf8(result.stage.c_str()), QString::fromUtf8(result.error.c_str()));
            for (const auto& warning : result.warnings) message += "\n" + QString::fromUtf8(warning.c_str());
            emit finished(result.succeeded(), message);
        }, Qt::QueuedConnection);
    };
}
QtExportController::~QtExportController() { shutdown(); }
bool QtExportController::start(ExportRequest request, QString* error) {
    if (shutdown_) { if (error) *error = tr("Export controller is shut down."); return false; }
    std::string reason;
    if (!engine_.start(std::move(request), &reason)) { if (error) *error = QString::fromUtf8(reason.c_str()); return false; }
    activeSession_ = engine_.progress().sessionId;
    return true;
}
void QtExportController::cancel() {
    engine_.cancel();
}
void QtExportController::shutdown() {
    if (shutdown_) return;
    shutdown_ = true;
    alive_->store(false);
    engine_.shutdown();
    if (progressDialog_) { progressDialog_->close(); progressDialog_->deleteLater(); progressDialog_ = nullptr; }
}

void QtExportController::chooseAndExport(QWidget* parent) {
    if (running() || progressDialog_) { if (progressDialog_) progressDialog_->show(); return; }
    // Capture document and graph before opening the dialog. Source-preview mode
    // and subsequent editor revisions never alter this request.
    ExportRequest request;
    request.snapshot = session_->snapshot();
    if (player_) request.effectGraph = player_->effectGraphSnapshot();
    const auto* timeline = request.snapshot.activeTimeline();
    if (!timeline || timeline->totalFrames() == 0) { QMessageBox::information(parent, tr("Export Timeline"), tr("The timeline is empty.")); return; }
    QDialog dialog(parent);
    dialog.setObjectName("exportTimelineDialog");
    dialog.setWindowTitle(tr("Export Timeline"));
    auto* form = new QFormLayout(&dialog);
    const auto description = tr("%1 — %2 × %3, %4 fps, %5 frames")
        .arg(QString::fromUtf8(timeline->name.c_str())).arg(timeline->width).arg(timeline->height)
        .arg(timeline->fps).arg(timeline->totalFrames());
    auto* summary = new QLabel(description, &dialog);
    summary->setWordWrap(true); form->addRow(summary);
    auto* streams = new QComboBox(&dialog);
    streams->setObjectName("exportStreams");
    streams->addItems({tr("Video and audio"), tr("Video only"), tr("Audio only")});
    form->addRow(tr("Streams"), streams);
    auto* first = new QLineEdit("0", &dialog);
    auto* end = new QLineEdit(QString::number(timeline->totalFrames()), &dialog);
    first->setObjectName("exportFirstFrame");
    end->setObjectName("exportEndFrame");
    for (auto* edit : {first,end})
        edit->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{1,19}"), edit));
    form->addRow(tr("First frame (from 0)"), first);
    form->addRow(tr("End frame (excluded)"), end);
    auto* path = new QLineEdit(&dialog); path->setObjectName("exportPath");
    auto* browse = new QPushButton(tr("Browse..."), &dialog);
    auto* pathLayout = new QHBoxLayout; pathLayout->addWidget(path); pathLayout->addWidget(browse); form->addRow(tr("MP4 output"), pathLayout);
    connect(browse, &QPushButton::clicked, &dialog, [&]() {
        const auto file = QFileDialog::getSaveFileName(&dialog, tr("Export Timeline"), path->text().isEmpty() ? "Timeline.mp4" : path->text(), tr("MP4 video (*.mp4)"), nullptr, QFileDialog::DontConfirmOverwrite);
        if (!file.isEmpty()) path->setText(file);
    });
    auto* codec = new QComboBox(&dialog); codec->setObjectName("exportCodec"); codec->addItems({"H.264", "H.265"}); form->addRow(tr("Codec"), codec);
    auto* crf = new QSpinBox(&dialog); crf->setObjectName("exportCrf"); crf->setRange(0, 51); crf->setValue(20); form->addRow(tr("CRF"), crf);
    connect(codec, &QComboBox::currentIndexChanged, &dialog, [crf](int index) {
        // Follow codec defaults until the user has chosen a custom CRF.
        const int previousDefault = index == 0 ? 24 : 20;
        if (crf->value() == previousDefault) crf->setValue(index == 0 ? 20 : 24);
    });
    const auto& colors = request.snapshot.project().colorSettings;
    auto* standard = new QComboBox(&dialog);
    standard->setObjectName("exportStandard");
    standard->addItem(tr("SDR Rec.709"));
    if (renderer::color::videoOutput(colors, false).video.enabled) {
        standard->addItems({"PQ Main10","HLG Main10","HDR10 Main10"});
        if (colors.video.mode == ProjectMode::Hdr)
            standard->setCurrentIndex(colors.video.standard == HdrStandard::Pq ? 1 : 2);
    }
    form->addRow(tr("Delivery"),standard);
    auto* metadata = new QWidget(&dialog);
    auto* fields = new QFormLayout(metadata);
    auto* primaries = new QComboBox(metadata);
    primaries->addItems({"BT.2020 / D65","P3 / D65"});
    fields->addRow(tr("Mastering display"),primaries);
    auto* black = new QDoubleSpinBox(metadata);
    black->setDecimals(4); black->setRange(0,100); black->setValue(0.005);
    fields->addRow(tr("Minimum (nit)"),black);
    auto level = [&](QString name) {
        auto* box = new QSpinBox(metadata);
        box->setRange(0,10000); box->setSpecialValueText(tr("Unknown"));
        fields->addRow(name,box); return box;
    };
    auto* peak = level(tr("Maximum (nit)"));
    auto* cll = level("MaxCLL");
    auto* fall = level("MaxFALL");
    auto* verified = new QCheckBox(tr("I verified these values for this delivery"),metadata);
    fields->addRow(verified);
    form->addRow(metadata);
    VideoDelivery delivery;
    auto* preset = new QComboBox(&dialog); preset->setObjectName("exportPreset");
    preset->addItems({"ultrafast", "superfast", "veryfast", "faster", "fast", "medium", "slow", "slower", "veryslow"}); preset->setCurrentText("medium"); form->addRow(tr("Preset"), preset);
    auto* backend = new QComboBox(&dialog);
    backend->setObjectName("exportBackend");
    backend->addItem(tr("Software"), int(EncoderBackend::Software));
    backend->addItem("NVIDIA NVENC", int(EncoderBackend::NVENC));
    backend->addItem("AMD AMF", int(EncoderBackend::AMF));
    form->addRow(tr("Encoder"), backend);
    auto* rate = new QSpinBox(&dialog);
    rate->setObjectName("exportBitRate");
    rate->setRange(1, 500);
    rate->setValue(25);
    form->addRow(tr("Bitrate (Mbps)"), rate);
    auto* fallback = new QCheckBox(tr("Allow software fallback with the same delivery settings"), &dialog);
    fallback->setObjectName("exportSoftwareFallback");
    form->addRow(fallback);
    const auto savedView = QString::fromUtf8(colors.exportOutput.display.c_str()) + " / " +
                           QString::fromUtf8(colors.exportOutput.view.c_str());
    const auto updateDelivery = [=] {
        const bool video = streams->currentIndex() != 2;
        const int target = standard->currentIndex();
        standard->setEnabled(video);
        codec->setEnabled(video && target == 0);
        if (video && target) codec->setCurrentIndex(1);
        metadata->setVisible(video && target == 3);
        backend->setEnabled(video && target != 3);
        if (target == 3) backend->setCurrentIndex(0);
        const bool hardware = backend->currentIndex() != 0;
        rate->setEnabled(video && hardware);
        fallback->setEnabled(video && hardware);
        crf->setEnabled(video && !hardware);
        preset->setEnabled(video && !hardware);
        const auto output = target ? tr("BT.2020 / %1 / 10-bit limited").arg(standard->currentText()) :
            standard->count() > 1 ? tr("Rec.709 / gamma 2.4 / 8-bit limited") : savedView;
        summary->setText(video ? description + "\n" + output : description);
    };
    connect(standard, &QComboBox::currentIndexChanged, &dialog, updateDelivery);
    connect(backend, &QComboBox::currentIndexChanged, &dialog, updateDelivery);
    connect(streams, &QComboBox::currentIndexChanged, &dialog, updateDelivery);
    updateDelivery();
    auto* hint = new QLabel(tr("Export uses this captured timeline. Editing can continue during export. HDR10 requires software encoding and verified delivery metadata."), &dialog);
    hint->setWordWrap(true); form->addRow(hint);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog); form->addRow(buttons);
    buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
    connect(path, &QLineEdit::textChanged, &dialog, [=](const QString& text) { buttons->button(QDialogButtonBox::Ok)->setEnabled(!text.trimmed().isEmpty()); });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&]() {
        bool okBegin = false, okEnd = false;
        const auto a = first->text().toLongLong(&okBegin);
        const auto b = end->text().toLongLong(&okEnd);
        if (!okBegin || !okEnd || a < 0 || a >= b || b > timeline->totalFrames()) {
            QMessageBox::warning(&dialog, tr("Invalid range"),
                tr("Choose a non-empty interval between 0 and %1.").arg(timeline->totalFrames()));
            return;
        }
        delivery = {};
        if (streams->currentIndex() != 2) {
            delivery.standard = static_cast<VideoStandard>(standard->currentIndex());
            if (delivery.standard == VideoStandard::Hdr10) {
                auto& m = delivery.mastering.emplace();
                m.chromaticities = primaries->currentIndex() == 0 ?
                    std::array{0.708,0.292,0.170,0.797,0.131,0.046,0.3127,0.3290} :
                    std::array{0.680,0.320,0.265,0.690,0.150,0.060,0.3127,0.3290};
                m.minNits = black->value(); m.maxNits = peak->value();
                m.maxCll = cll->value(); m.maxFall = fall->value();
                delivery.verified = verified->isChecked();
            }
            if (auto why = delivery.error(); !why.empty()) {
                QMessageBox::warning(&dialog,tr("Invalid delivery"),QString::fromStdString(why));
                return;
            }
        }
        dialog.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    QString output = path->text().trimmed();
    if (!output.endsWith(".mp4", Qt::CaseInsensitive)) output += ".mp4";
    if (QFileInfo::exists(output)) {
        if (QMessageBox::question(parent, tr("Replace Output"), tr("Replace %1?").arg(output), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        request.overwrite = true;
    }
    auto& config = request.configuration.emplace();
    config.range = {first->text().toLongLong(), end->text().toLongLong()};
    auto& target = config.targets.emplace_back();
    target.outputPath = QFileInfo(output).absoluteFilePath().toUtf8().toStdString();
    target.overwrite = request.overwrite;
    target.videoCodec = codec->currentIndex() == 0 ? ExportVideoCodec::H264 : ExportVideoCodec::H265;
    target.delivery = delivery;
    target.bitDepth = delivery.hdr() ? 10 : 8;
    target.video = streams->currentIndex() != 2;
    if (target.video) {
        target.backend = static_cast<EncoderBackend>(backend->currentData().toInt());
        if (target.backend == EncoderBackend::Software) {
            target.crf = crf->value();
            target.preset = preset->currentText().toStdString();
        } else {
            target.bitRate = rate->value() * 1000000;
            target.allowSoftwareFallback = fallback->isChecked();
        }
    }
    if (streams->currentIndex() == 1) target.audio.clear();
    QString error;
    if (!start(std::move(request), &error)) { QMessageBox::critical(parent, tr("Cannot Export"), error); return; }
    auto* progress = new QDialog(parent);
    progress->setObjectName("exportProgress");
    progress->setWindowTitle(tr("Export Timeline"));
    progress->setMinimumWidth(340);
    auto* layout = new QVBoxLayout(progress);
    status_ = new QLabel(tr("Preparing frozen timeline…"), progress);
    progressBar_ = new QProgressBar(progress);
    progressBar_->setRange(0, 1000);
    progressBar_->setValue(0);
    layout->addWidget(status_);
    layout->addWidget(progressBar_);
    auto* controls = new QDialogButtonBox(progress);
    pause_ = controls->addButton(tr("Pause"), QDialogButtonBox::ActionRole);
    pause_->setEnabled(false);
    controls->addButton(tr("Cancel Export"), QDialogButtonBox::RejectRole);
    layout->addWidget(controls);
    progressDialog_ = progress;
    connect(pause_.data(), &QPushButton::clicked, progress, [this] {
        if (engine_.progress().state == ExportState::Paused) engine_.resume();
        else engine_.pause();
    });
    connect(controls, &QDialogButtonBox::rejected, progress, &QDialog::reject);
    connect(progress, &QDialog::rejected, this, &QtExportController::cancel);
    progress->show();
}
} // namespace heisenberg::ui
