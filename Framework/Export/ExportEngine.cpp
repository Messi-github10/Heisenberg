#include "ExportEngine.hpp"

#include <Composition/CompositionBuilder.hpp>
#include <RenderEngine/ColorManagement/Output/OutputTransform.hpp>

#include <atomic>
#include <mutex>

namespace heisenberg {
ExportSessionConfig freezeExport(ExportRequest request) {
    ExportSessionConfig config;
    config.effectGraph = std::move(request.effectGraph);
    if (request.configuration) {
        config.output = std::move(*request.configuration);
    } else {
        auto& target = config.output.targets.emplace_back();
        target.outputPath = std::move(request.outputPath);
        const auto& colors = request.snapshot.project().colorSettings;
        const bool hdr = colors.video.mode == ProjectMode::Hdr &&
                         renderer::color::videoOutput(colors, false).video.enabled;
        target.videoCodec =
            request.videoCodec.value_or(hdr ? ExportVideoCodec::H265 : ExportVideoCodec::H264);
        if (hdr) {
            target.delivery.standard =
                colors.video.standard == HdrStandard::Pq ? VideoStandard::Pq : VideoStandard::Hlg;
            target.bitDepth = 10;
        }
        target.crf = request.crf;
        target.preset = std::move(request.preset);
        target.overwrite = request.overwrite;
        config.output.hardwareDecode = request.hardwareDecode;
        config.output.allowDecodeFallback = request.allowDecodeFallback;
    }
    try {
        auto& reason = config.preparationError;
        if (!CompositionBuilder::build(request.snapshot, config.plan, &reason) && reason.empty()) {
            reason = "Cannot prepare export composition";
        }
        const auto resolver = request.snapshot.resolver();
        for (const auto& entry : request.snapshot.manifest().entries()) {
            config.protectedPaths.push_back(resolver.expectedPath(entry.id));
        }
        const auto& root = request.snapshot.projectDir();
        if (!root.empty()) {
            for (const auto* name : {"/project.json", "/media.json"}) {
                config.protectedPaths.push_back(root + name);
            }
        }
    } catch (const std::exception& e) {
        config.preparationError = e.what();
    } catch (...) {
        config.preparationError = "Unknown export preparation failure";
    }
    return config;
}

struct ExportEngine::Impl {
    std::mutex startMutex;
    std::atomic<std::shared_ptr<ExportSession>> session;
};

ExportEngine::ExportEngine() : impl_(std::make_unique<Impl>()) {}

ExportEngine::~ExportEngine() {
    shutdown();
}

PreflightReport ExportEngine::preflight(ExportRequest request) {
    return heisenberg::preflight(freezeExport(std::move(request)));
}

bool ExportEngine::start(ExportRequest request, std::string* error) {
    auto fail = [error](const std::string& reason) {
        if (error) {
            *error = reason;
        }
        return false;
    };
    if (!request.configuration && request.outputPath.empty()) {
        return fail("Export output path is empty");
    }
    std::unique_lock lock(impl_->startMutex, std::try_to_lock);
    if (!lock) {
        return fail("Export startup in progress");
    }
    if (auto previous = impl_->session.load()) {
        if (previous->onWorker()) {
            return fail("Start a new export outside worker callbacks");
        }
        if (previous->running()) {
            return fail("An export is already running");
        }
        previous->wait();
    }
    auto next = std::make_shared<ExportSession>(
        freezeExport(std::move(request)), ExportCallbacks{onProgress, onFinished}
    );
    impl_->session.store(next);
    next->start();
    return true;
}

void ExportEngine::cancel() {
    if (auto s = impl_->session.load()) {
        s->cancel();
    }
}

void ExportEngine::wait() {
    if (auto s = impl_->session.load()) {
        s->wait();
    }
}

void ExportEngine::shutdown() {
    cancel();
    wait();
}

bool ExportEngine::pause() {
    auto s = impl_->session.load();
    return s && s->pause();
}

bool ExportEngine::resume() {
    auto s = impl_->session.load();
    return s && s->resume();
}

bool ExportEngine::running() const {
    auto s = impl_->session.load();
    return s && s->running();
}

ExportProgress ExportEngine::progress() const {
    auto s = impl_->session.load();
    return s ? s->progress() : ExportProgress{};
}

ExportResult ExportEngine::result() const {
    auto s = impl_->session.load();
    return s ? s->result() : ExportResult{};
}
} // namespace heisenberg
