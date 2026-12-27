#include <ResourceSystem/Runtime/GpuRuntime.hpp>
#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>
#include <ResourceSystem/ResourceSystem.hpp>
#include <ThreadSystem/ThreadManager/ThreadManager.hpp>
#include <QFileInfo>
#include <QString>
#include <Backend/MediaInfoProbe.hpp>
#include <MainWidget/MainWindow.hpp>
#include <Backend/PlayerController.hpp>
#include <Backend/EditorSession.hpp>
#include <Backend/QtExportController.hpp>
#include <Preview/IPreviewer.hpp>
#include <Utiles/Logger/Logger.hpp>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("Heisenberg");
    qRegisterMetaType<heisenberg::ui::MediaInfoReport>();

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addPositionalArgument("path","Project or media file","[path]");
    parser.addOption({"decode-device","Require D3D11 adapter ID for hardware decoding.","id"});
    parser.addOption({"render-device","Require Vulkan adapter ID for rendering.","id"});
    parser.addOption({"no-host-transfer","Disable hardware frame readback for rendering."});
    parser.process(app);
    heisenberg::resource::ResourceConfig config;
    config.host = !parser.isSet("no-host-transfer");
    auto choose = [&](const QString& option,heisenberg::resource::Role& role) {
        if (!parser.isSet(option)) return true;
        bool ok=false;
        auto id=parser.value(option).toULongLong(&ok,0);
        if (!ok || !id) return false;
        role={heisenberg::resource::Policy::Require,id};
        return true;
    };
    if (!choose("decode-device",config.decode) || !choose("render-device",config.render)) {
        QMessageBox::critical(nullptr,"Heisenberg","Invalid adapter ID. See Playback > GPU and Memory.");
        return 2;
    }
    heisenberg::Logger::Init();

    heisenberg::ThreadManager threads;
    threads.startWithApplicationJobs();
    heisenberg::resource::ResourceSystem resources(config, heisenberg::renderer::createGpuDeviceProvider());
    heisenberg::resource::ApplicationResources binding(resources);
    if (config.decode.id || config.render.id) {
        auto plans=resources.select({config.decode,config.render,{},config.host});
        if (!plans) {
            QMessageBox::critical(nullptr,"Heisenberg", plans.error==heisenberg::resource::Error::NoTransferPath
                ? "NoTransferPath: the selected adapters require host transfer."
                : "Requested adapter unavailable. See Playback > GPU and Memory for current IDs.");
            threads.shutdown();
            heisenberg::Logger::Shutdown();
            return 2;
        }
    }
    threads.startThread({heisenberg::ThreadRole::ResourceMonitor,0}, "Resource monitor", {
        [&resources](std::stop_token stop) { resources.monitor(stop); }
    });
    heisenberg::ui::EditorSession editorSession;
    heisenberg::ui::PlayerController playerCtrl(&editorSession);
    playerCtrl.setHardwareDecode(true);

    MainWindow mainWindow(&editorSession);
    heisenberg::ui::QtExportController exportCtrl(&editorSession, &playerCtrl);
    QObject::connect(&mainWindow, &MainWindow::exportTimelineRequested, &exportCtrl,
                     [&]() { exportCtrl.chooseAndExport(&mainWindow); });
    QObject::connect(&exportCtrl, &heisenberg::ui::QtExportController::finished,
                     &mainWindow, [&](bool, const QString& message) { mainWindow.showError(message); });
    QObject::connect(&mainWindow, &MainWindow::aboutToClose, &exportCtrl,
                     &heisenberg::ui::QtExportController::shutdown, Qt::DirectConnection);
    QObject::connect(&mainWindow, &MainWindow::aboutToClose,
                     &playerCtrl, &heisenberg::ui::PlayerController::shutdown,
                     Qt::DirectConnection);

    playerCtrl.bindVideoOutput(mainWindow.videoWidget());

    QObject::connect(&mainWindow, &MainWindow::playPauseClicked,
                     &playerCtrl, &heisenberg::ui::PlayerController::togglePlayPause);
    QObject::connect(&mainWindow, &MainWindow::scrubStarted,
                     &playerCtrl, &heisenberg::ui::PlayerController::beginScrub);
    QObject::connect(&mainWindow, &MainWindow::scrubFrameRequested,
                     &playerCtrl, &heisenberg::ui::PlayerController::scrubToFrame);
    QObject::connect(&mainWindow, &MainWindow::scrubFinished,
                     &playerCtrl, &heisenberg::ui::PlayerController::endScrub);
    QObject::connect(&mainWindow, &MainWindow::timelineSeekRequested,
                     &playerCtrl, &heisenberg::ui::PlayerController::seekTimelineFrame);
    QObject::connect(&mainWindow, &MainWindow::sourceSeekRequested,
                     &playerCtrl, &heisenberg::ui::PlayerController::seek);
    QObject::connect(&mainWindow, &MainWindow::markSourceInRequested,
                     &playerCtrl, &heisenberg::ui::PlayerController::markSourceIn);
    QObject::connect(&mainWindow, &MainWindow::markSourceOutRequested,
                     &playerCtrl, &heisenberg::ui::PlayerController::markSourceOut);
    QObject::connect(&mainWindow, &MainWindow::clearSourceRangeRequested,
                     &playerCtrl, &heisenberg::ui::PlayerController::clearSourceRange);
    QObject::connect(&playerCtrl, &heisenberg::ui::PlayerController::sourceMarkingChanged,
                     &mainWindow, [&]() {
                         mainWindow.setSourceMarking(playerCtrl.currentSourceMediaRef(),
                                                     playerCtrl.sourceMarkingAvailable());
                     });
    QObject::connect(&mainWindow, &MainWindow::openFileRequested,
                     &playerCtrl, &heisenberg::ui::PlayerController::openFile);
    QObject::connect(&mainWindow, &MainWindow::previewMediaRequested,
                     &playerCtrl, &heisenberg::ui::PlayerController::previewAsset);
    QObject::connect(&mainWindow, &MainWindow::timelinePreviewRequested,
                     &playerCtrl, [&]() { playerCtrl.showTimeline(); });
    QObject::connect(&playerCtrl, &heisenberg::ui::PlayerController::previewModeChanged,
                     &mainWindow, &MainWindow::setSourcePreview);
    QObject::connect(&playerCtrl, &heisenberg::ui::PlayerController::playbackFailed,
                     &mainWindow, &MainWindow::showError);
    QObject::connect(&mainWindow, &MainWindow::openEffectGraphRequested,
                     &playerCtrl, &heisenberg::ui::PlayerController::openEffectGraph);
    QObject::connect(&mainWindow, &MainWindow::hardwareDecodeToggled,
                     &playerCtrl, &heisenberg::ui::PlayerController::setHardwareDecode);
    QObject::connect(&playerCtrl, &heisenberg::ui::PlayerController::effectGraphPathChanged,
                     &mainWindow, [&]() {
                         mainWindow.setEffectGraphPath(playerCtrl.effectGraphPath());
                     });
    QObject::connect(&playerCtrl, &heisenberg::ui::PlayerController::effectGraphLoadFailed,
                     &mainWindow, &MainWindow::setEffectGraphError);

    QObject::connect(&playerCtrl, &heisenberg::ui::PlayerController::currentFileChanged,
                     &mainWindow, [&]() {
                         if (playerCtrl.previewingSource())
                             mainWindow.showFileInfo(playerCtrl.currentFile());
                     });
    QObject::connect(&playerCtrl, &heisenberg::ui::PlayerController::isPlayingChanged,
                     &mainWindow, [&]() { mainWindow.setPlayingState(playerCtrl.isPlaying()); });
    QObject::connect(&playerCtrl, &heisenberg::ui::PlayerController::currentTimeChanged,
                     &mainWindow, [&]() { mainWindow.setCurrentTime(playerCtrl.currentTime()); });
    QObject::connect(&playerCtrl, &heisenberg::ui::PlayerController::durationChanged,
                     &mainWindow, [&]() { mainWindow.setDuration(playerCtrl.duration()); });
    QObject::connect(&playerCtrl, &heisenberg::ui::PlayerController::frameCountChanged,
                     &mainWindow, [&]() { mainWindow.setFrameCount(playerCtrl.frameCount()); });

    mainWindow.show();

    if (!parser.positionalArguments().isEmpty()) {
        const QString path = parser.positionalArguments().first();
        const QFileInfo info(path);
        if (info.isDir() && QFileInfo(info.filePath() + "/project.json").exists()) {
            mainWindow.loadProjectPackage(path, false);
        } else {
            playerCtrl.openFile(path);
        }
    }

    LOG_INFO("Heisenberg started");

    int ret = app.exec();

    exportCtrl.shutdown();
    playerCtrl.shutdown();
    threads.stopThread({heisenberg::ThreadRole::ResourceMonitor,0});
    auto remaining = resources.shutdown(heisenberg::resource::Clock::now()+std::chrono::seconds(2));
    for (auto& [key,count] : remaining)
        LOG_WARN("Device {} generation {} still has {} references",key.id,key.generation,count);
    threads.shutdown();
    heisenberg::Logger::Shutdown();
    return ret;
}
