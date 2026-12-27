#include "DecodeScenarios.hpp"
#include <Composition/CompositionExecutor.hpp>
#include <chrono>
#include <cstring>
#include <ResourceSystem/Runtime/D3D11/D3D11Context.hpp>
#include <ResourceSystem/ResourceSystem.hpp>
#include <MultiMedia/MediaSource/HardwareDecodeBudget.hpp>
#include <thread>
#include <d3d11.h>
#include <d3d12.h>
#include <fstream>
#include <psapi.h>
#include <MultiMedia/MediaSource/DecoderSession.hpp>
#include <dxgi1_4.h>
#include <MultiMedia/MediaSource/MediaSourceFactory.hpp>
#include <wrl/client.h>
#include <iostream>
#include <array>
#include <string_view>
extern "C" {
#include <libavutil/imgutils.h>
#include <libavutil/hwcontext.h>
#include <libavutil/mathematics.h>
}

using namespace heisenberg;
using Clock = std::chrono::steady_clock;

static auto decoderContext() {
    auto lease = resource::applicationResources().videoDevice(resource::Api::D3D11);
    return lease.value.context<renderer::D3D11Context>();
}

// Measure DXGI process residency separately from estimated pool capacity.
static uint64_t localVideoBytes() {
    using Microsoft::WRL::ComPtr;
    auto owner = decoderContext();
    if (!owner) return 0;
    auto device = owner->acquireDevice();
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter3> memory;
    DXGI_QUERY_VIDEO_MEMORY_INFO usage{};
    if (!device || FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) ||
        FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter.As(&memory)) ||
        FAILED(memory->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &usage))) return 0;
    return usage.CurrentUsage;
}

// Deliver irregular requests across transport boundaries, including the final
// short block. The driver script checks every float against the original WAV.
static int jitteredHttp(const char* path, int count, const char* output) {
    using namespace media_source;
    if (count <= 0) return 2;
    auto source = createMediaSource();
    SourceConfig config;
    config.path = path;
    config.audio = {32000, 2, ChannelLayout::Stereo};
    auto deadline = Clock::now() + std::chrono::seconds(35);
    Context context{1, [&] { return Clock::now() >= deadline; }};
    const auto opened = source->open(config, context);
    if (!opened || !opened.value.sharedInput) return 1;
    std::ofstream file(output, std::ios::binary);
    constexpr int sizes[]{1024, 701, 8191, 1303};
    for (int begin = 0, index = 0; begin < count; ++index) {
        const int end = begin + std::min(count - begin, sizes[index % 4]);
        const auto result = source->audioSamples(begin, end, context);
        if (!result || result.value.size() != 1 || !result.value.front().gaps.empty()) return 1;
        const auto& pcm = result.value.front().pcm;
        if (!pcm || pcm->position() != begin || pcm->samples() != end - begin ||
            pcm->spec().channels != 2 || pcm->spec().sampleRate != 32000) return 1;
        std::vector<float> interleaved(2 * pcm->samples());
        pcm->toInterleaved(interleaved.data(), pcm->samples());
        file.write(reinterpret_cast<const char*>(interleaved.data()), pcm->bytes());
        begin = end;
    }
    file.close();
    return file ? 0 : 1;
}

// Remove only a private D3D12 device on the decoder adapter. Feed its real
// removal status through the session device probe without resetting the OS GPU.
static int removedDevice(const char* path) {
    using namespace media_source;
    using Microsoft::WRL::ComPtr;
    auto owner = decoderContext();
    if (!owner) return 1;
    auto& device = *owner;
    auto decoder = device.acquireDevice();
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<ID3D12Device5> probe;
    if (!decoder || FAILED(decoder->QueryInterface(IID_PPV_ARGS(&dxgi))) ||
        FAILED(dxgi->GetAdapter(&adapter)) ||
        FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&probe)))) return 1;
    auto identity = [&] {
        auto current = device.identity();
        current.valid = current.valid && SUCCEEDED(probe->GetDeviceRemovedReason());
        return current;
    };
    DecoderSession recover(identity), strict(identity);
    SourceConfig config;
    config.path = path;
    config.hardware = true;
    config.audio = {48000, 2, ChannelLayout::Stereo};
    if (!recover.open(config, {})) return 1;
    config.allowFallback = false;
    if (!strict.open(config, {})) return 1;
    for (auto* session : {&recover, &strict}) {
        if (!session->videoFrame({}, {}) || session->info().backend != Backend::D3D11VA) return 1;
    }
    const auto start = Clock::now();
    probe->RemoveDevice();
    const auto reason = probe->GetDeviceRemovedReason();
    if (SUCCEEDED(reason) || !device.identity().valid) return 1;
    const MediaTime next{1, {1, 24}};
    const auto rejected = strict.videoFrame(next, {});
    if (rejected.status != Status::Failure || rejected.reason != Reason::Backend ||
        strict.statistics().fallbacks != 0) return 1;
    // Interrupt exactly after selecting software recovery. The next request
    // must resume at the lost frame without publishing a stale texture or
    // consuming a second fallback.
    const auto interrupted = recover.videoFrame(next, {2, [&] {
        return recover.statistics().fallbacks != 0;
    }});
    if (interrupted.status != Status::Cancelled || interrupted.value.frame ||
        recover.statistics().fallbacks != 1) return 1;
    auto restored = recover.videoFrame(next, {3});
    if (!restored || !restored.value.covers(next) || restored.value.approximate ||
        recover.info().backend != Backend::Software || recover.statistics().fallbacks != 1 ||
        !recover.videoFrame({2, {1, 24}}, {}) || recover.statistics().fallbacks != 1) return 1;
    strict.close();
    recover.close();
    const auto usage = HardwareDecodeBudget::usage();
    if (usage.pools || usage.reservedBytes || usage.surfaces) return 1;
    std::cout << "removed_us," << std::chrono::duration_cast<std::chrono::microseconds>(
        Clock::now() - start).count() << ',' << reason << std::endl;
    return 0;
}

static int interruptedHttp(const char* path) {
    using namespace media_source;
    auto source = createMediaSource();
    SourceConfig config;
    config.path = path;
    config.audio = {48000, 2, ChannelLayout::Stereo};
    auto deadline = Clock::now() + std::chrono::seconds(5);
    Context context{1, [&] { return Clock::now() >= deadline; }};
    const auto opened = source->open(config, context);
    if (!opened || !opened.value.sharedInput || !source->audioSamples(0, 1024, context)) {
        std::cerr << "HTTP probe did not reach PCM delivery: " << opened.error << std::endl;
        return 1;
    }
    deadline = Clock::now() + std::chrono::milliseconds(200);
    const auto blocked = source->audioSamples(1024, 500000, context);
    source->close();
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - deadline).count();
    if (blocked.status != Status::Cancelled || us < 0 || us > 1000000) {
        std::cerr << "HTTP cancellation failed: " << blocked.error << " elapsed " << us << std::endl;
        return 1;
    }
    std::cout << "cancel_us," << us << std::endl;
    return 0;
}

// Run in a separate process so we never replace the application's device.
static int restartDevice(const char* path) {
    using namespace media_source;
    auto owner = decoderContext();
    if (!owner) return 1;
    auto& device = *owner;
    auto prior = device.acquireDevice();
    if (!prior) return 1;
    SourceConfig config;
    config.path = path;
    config.audio = {48000, 2, ChannelLayout::Stereo};
    auto reference = createMediaSource();
    if (!reference->open(config)) return 1;
    std::array<VideoSample, 2> expected;
    for (int i = 0; i <= 193; ++i) {
        auto result = reference->videoFrame({i, {1, 24}});
        if (!result) return 1;
        if (i >= 192) expected[i - 192] = std::move(result.value);
    }
    config.hardware = true;
    auto preview = createMediaSource();
    auto exporting = createMediaSource();
    auto live = createMediaSource();
    if (!preview->open(config) || !exporting->open(config)) return 1;
    config.forwardOnly = true;
    config.audioSelection.mode = AudioSelection::Mode::Disabled;
    if (!live->open(config) || !live->videoFrame({})) return 1;
    auto held = preview->videoFrame({30, {1, 24}});
    if (!held || !exporting->videoFrame({191, {1, 24}}) ||
        !exporting->audioSamples(0, 8192) || HardwareDecodeBudget::usage().pools != 3) return 1;
    const auto generation = device.identity().generation;
    const auto audio = exporting->statistics().audioFrames;
    const auto start = Clock::now();
    auto& resources = resource::applicationResources();
    auto old = resources.videoDevice(resource::Api::D3D11);
    if (!old || !resources.reportFailure(old.value.key(), DXGI_ERROR_DEVICE_REMOVED, "restart")) return 1;
    auto replacement = decoderContext();
    if (!replacement) return 1;
    if (!replacement->identity().valid || generation == replacement->identity().generation ||
        replacement->device() == prior.get()) return 1;
    const auto restored = Clock::now();
    for (int i = 0; i < 2; ++i) {
        const MediaTime target{192 + i, {1, 24}};
        auto output = exporting->videoFrame(target);
        if (!output || !output.value.covers(target) || output.value.approximate ||
            exporting->info().backend != Backend::Software || exporting->statistics().fallbacks != 1) return 1;
        auto* actual = output.value.frame->get();
        auto* wanted = expected[i].frame->get();
        if (actual->pts != wanted->pts || actual->format != AV_PIX_FMT_YUV420P ||
            actual->width != 160 || actual->height != 90) return 1;
        for (int plane = 0; plane < 3; ++plane)
            for (int y = 0; y < (plane ? 45 : 90); ++y)
                if (std::memcmp(actual->data[plane] + y * actual->linesize[plane],
                                wanted->data[plane] + y * wanted->linesize[plane], plane ? 80 : 160)) return 1;
    }
    const auto delivered = Clock::now();
    if (!exporting->audioSamples(0, 8192) || exporting->statistics().audioFrames != audio ||
        live->videoFrame({1, {1, 24}}).reason != Reason::Unreachable ||
        !preview->videoFrame({31, {1, 24}}) || preview->statistics().fallbacks != 1) return 1;
    config.forwardOnly = false;
    config.allowFallback = false;
    if (!preview->open(config) || !preview->videoFrame({}) ||
        preview->info().deviceGeneration != replacement->identity().generation ||
        preview->info().backend != Backend::D3D11VA) return 1;
    preview->close();
    exporting->close();
    live->close();
    if (HardwareDecodeBudget::usage().pools != 1) return 1;
    held = {};
    const auto usage = HardwareDecodeBudget::usage();
    if (usage.pools || usage.reservedBytes || usage.surfaces) return 1;
    std::cout << "restart_us," << std::chrono::duration_cast<std::chrono::microseconds>(restored - start).count()
              << ',' << std::chrono::duration_cast<std::chrono::microseconds>(delivered - restored).count() << std::endl;
    return 0;
}

struct Reference {
    std::vector<uint8_t> pixels;
    std::vector<float> pcm;
    bool operator==(const Reference&) const = default;
};

// Measure video-only batches separately from single-source A/V. The caller
// checks every layer against the independent FFmpeg display-order oracle.
int batches(const CompositionPlan& base, int randomCount) {
    std::cout << "mode,layers,request,target,layer,actual,video_us,opens,seeks,approximate,error_s,image_hash,queue_ns,source_ns,dispatch_ns,assembly_ns\n";
    auto run = [&](int count, std::string_view mode, std::vector<int> targets) {
        const bool scrub = mode == "scrub";
        auto plan = base;
        plan.tracks.clear();
        plan.frameCount = scrub ? 300 : 90;
        for (int i = 0; i < count; ++i) {
            auto clip = base.tracks.front().clips.front();
            clip.id = "c" + std::to_string(i);
            clip.trimStartFrame = 30 * i;
            clip.durationFrames = plan.frameCount;
            plan.tracks.push_back({"t" + std::to_string(i), ClipType::Video, false, false, {clip}});
        }
        CompositionExecutor executor;
        CompositionExecutor::Options options;
        options.sessionLimit = mode == "one" ? 1 : 8;
        options.parallel = mode == "parallel";
        if (scrub) options.errorPolicy = CompositionErrorPolicy::Preview;
        if (!executor.open(plan, options)) return false;
        auto submit = Clock::now();
        for (size_t j = 0; j < targets.size(); ++j) {
            if (scrub) std::this_thread::sleep_until(submit + std::chrono::milliseconds(8 * j));
            auto tolerance = scrub && j + 1 < targets.size() ? 0.25 : 0.0;
            auto start = Clock::now();
            auto video = executor.videoFrame(targets[j], {j + 1, {}, tolerance});
            auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
            if (!video || video.value.layers.size() != count || video.value.degraded ||
                video.value.maxSourceErrorSeconds > tolerance) return false;
            for (int i = 0; i < count; ++i) {
                const auto& layer = video.value.layers[i];
                auto* frame = layer.frame->get();
                std::array<uint8_t, 160 * 90 * 3 / 2> pixels{};
                if (!layer.approximate && (layer.requested < layer.begin || !(layer.requested < layer.end))) return false;
                if (layer.clipId != plan.tracks[i].clips.front().id ||
                    frame->format != AV_PIX_FMT_YUV420P || frame->width != 160 || frame->height != 90 ||
                    av_image_copy_to_buffer(pixels.data(), static_cast<int>(pixels.size()), frame->data,
                        frame->linesize, AV_PIX_FMT_YUV420P, 160, 90, 1) < 0) return false;
                const auto actual = av_rescale_q(frame->pts, frame->time_base, {1, 24});
                const auto expected = (targets[j] + i * 30) * 24 / 30;
                if (video.value.approximate ? (!tolerance || actual > expected ||
                    !(frame->flags & AV_FRAME_FLAG_KEY)) : actual != expected) return false;
                std::cout << mode << ',' << count << ',' << j << ',' << targets[j] << ',' << i << ','
                          << actual << ',' << elapsed << ',' << executor.statistics().opens << ','
                          << executor.statistics().seeks << ',' << video.value.approximate << ','
                          << video.value.maxSourceErrorSeconds << ',' << checksum(pixels.data(), pixels.size())
                          << ',' << video.value.queueNs << ',' << video.value.sourceNs
                          << ',' << video.value.dispatchNs << ',' << video.value.assemblyNs << '\n';
            }
        }
        return true;
    };
    if (!run(1, "scrub", {14, 4, 15, 64, 61, 240, 30, 240, 31, 30, 31})) return 1;
    auto targets = decodeTargets(randomCount);
    for (auto& target : targets) target %= 90;
    for (int count : {1, 2, 4, 8})
        for (auto mode : {"one", "serial", "parallel"})
            if (!run(count, mode, targets)) return 1;
    return 0;
}

// Fixed fixture from HeisenbergFrameworkTestMedia. Measure through delivery,
// then validate the entire visible picture and all PCM outside the timer.
int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: DecodeBenchmark executor_24fps_bframes_10s.mp4 [random-count] [default|native|prefetch|cache|shared|skip|batches|gpu|direct|restart|removed|http|jitter|soak|soak-gpu] [pcm-output]\n";
        return 2;
    }
    CompositionPlan plan;
    plan.settings = TimelineSettings::fromTimelineSettings(160, 90, 30);
    const std::string_view mode = argc > 3 ? argv[3] : "default";
    const bool soak = mode == "soak" || mode == "soak-gpu";
    const int cycles = soak && argc > 2 ? std::stoi(argv[2]) : 1;
    if (cycles < 1) return 2;
    CompositionExecutor::Options options;
    Microsoft::WRL::ComPtr<ID3D11Query> completion;
    if (mode == "restart") return restartDevice(argv[1]);
    if (mode == "removed") return removedDevice(argv[1]);
    if (mode == "jitter") return argc == 5 ? jitteredHttp(argv[1], std::stoi(argv[2]), argv[4]) : 2;
    if (mode == "http") return interruptedHttp(argv[1]);
    if (mode == "native")
        plan.settings = TimelineSettings(plan.settings.videoSpec(), {44100, 1, ChannelLayout::Mono});
    else if (mode == "prefetch") options.prefetch = true;
    else if (mode == "cache") options.historyFrames = 16;
    else if (mode == "skip") options.skipNonReference = true;
    else if (mode == "shared") options.sharedInput = true;
    else if (mode == "gpu" || mode == "direct" || mode == "soak-gpu") {
        if (!decoderContext()) return 1;
        if (mode == "direct") {
            auto owner = decoderContext();
            if (!owner) return 1;
            auto device = owner->acquireDevice();
            D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT, 0};
            if (!device || FAILED(device->CreateQuery(&desc, &completion))) return 1;
        }
        options.hardwareDecode = true;
        options.allowFallback = false;
    } else if (!soak && mode != "default" && mode != "batches") return 2;
    plan.frameCount = 300;
    CompositionClip clip;
    clip.id = "clip";
    clip.sourcePath = argv[1];
    clip.durationFrames = plan.frameCount;
    plan.tracks = {{"track", ClipType::Video, false, false, {clip}}};
    if (mode == "batches") return batches(plan, argc > 2 ? std::stoi(argv[2]) : 0);
    std::array<Reference, 300> reference;
    if (soak)
        std::cout << "cycle,elapsed_ms,private_bytes,handles,video_bytes,surfaces,pool_bytes,opens,reopens,fallbacks\n";
    else std::cout << "phase,target,expected,actual,begin,end,video_us,audio_us,opens,reopens,seeks,flushes,video_frames,skip_packets,prefetched,retries,surfaces,pool_bytes,image_hash,audio_hash,valid,video_hits,audio_reused,audio_replays,audio_seeks,peak_packet_bytes,fallbacks,read_packets,packet_stalls,packet_wait_ns,dxgi_local_bytes,readback_bytes\n";
    const auto started = Clock::now();
    CompositionExecutor executor;
    for (int pass = 0; pass < (soak ? cycles : 2); ++pass) {
        const bool sequential = pass == 0;
        if ((!soak || sequential) && !executor.open(plan, options)) return 2;
        std::vector<int> targets;
        if (!sequential && !soak) targets = decodeTargets(argc > 2 ? std::stoi(argv[2]) : 0);
        if (sequential || soak) {
            for (int i = 0; i < 300; ++i) targets.push_back(i);
        }
        for (int i : targets) {
            auto begin = plan.settings.audioSamplePosition(i);
            auto end = plan.settings.audioSamplePosition(i + 1);
            auto start = Clock::now();
            auto video = executor.videoFrame(i);
            auto freeFrame = [](AVFrame* f) { av_frame_free(&f); };
            std::unique_ptr<AVFrame, decltype(freeFrame)> staging(nullptr, freeFrame);
            auto ready = Clock::now();
            if (options.hardwareDecode && video && !video.value.layers.empty()) {
                if (completion) {
                    // Include completion of previously issued GPU work. The
                    // transfer below is solely for the independent pixel check.
                    auto owner = decoderContext();
                    if (!owner) return 1;
                    std::lock_guard guard(renderer::D3D11Context::access(owner->device()));
                    auto* context = owner->context();
                    context->End(completion.Get());
                    context->Flush();
                    HRESULT status;
                    while ((status = context->GetData(completion.Get(), nullptr, 0,
                                                      D3D11_ASYNC_GETDATA_DONOTFLUSH)) == S_FALSE) {
                        if (Clock::now() - start > std::chrono::seconds(3)) return 1;
                        std::this_thread::yield();
                    }
                    if (FAILED(status)) return 1;
                    ready = Clock::now();
                }
                auto* hw = video.value.layers.front().frame->get();
                staging.reset(av_frame_alloc());
                if (!staging || hw->format != AV_PIX_FMT_D3D11 ||
                    av_hwframe_transfer_data(staging.get(), hw, 0) < 0 ||
                    staging->format != AV_PIX_FMT_NV12 || staging->width != 160 || staging->height != 90) return 1;
            }
            auto middle = Clock::now();
            auto audio = executor.audioSamples(begin, end);
            auto stop = Clock::now();
            if (!video || video.value.layers.empty() || video.value.degraded || !audio || audio.degraded || !audio.value) {
                std::cerr << i << ' ' << video.error << ' ' << audio.error << '\n';
                return 1;
            }
            auto frame = video.value.layers.front().frame->get();
            Reference result;
            result.pixels.resize(160 * 90 * 3 / 2);
            if (staging) {
                for (int y = 0; y < 90; ++y)
                    std::copy_n(staging->data[0] + y * staging->linesize[0], 160, result.pixels.data() + 160 * y);
                for (int y = 0; y < 45; ++y)
                    for (int x = 0; x < 160; ++x)
                        result.pixels[160 * 90 + (x % 2) * 80 * 45 + y * 80 + x / 2] =
                            staging->data[1][y * staging->linesize[1] + x];
            } else if (frame->format != AV_PIX_FMT_YUV420P || frame->width != 160 || frame->height != 90 ||
                av_image_copy_to_buffer(result.pixels.data(), static_cast<int>(result.pixels.size()),
                    frame->data, frame->linesize, AV_PIX_FMT_YUV420P, 160, 90, 1) < 0) return 1;
            for (int channel = 0; channel < audio.value->spec().channels; ++channel) {
                auto samples = audio.value->channelRo(channel);
                result.pcm.insert(result.pcm.end(), samples, samples + audio.value->samples());
            }
            auto actual = av_rescale_q(frame->pts, frame->time_base, {1, 24});
            if (sequential) reference[i] = result;
            bool ok = actual == i * 24 / 30 && result == reference[i] &&
                audio.value->position() == begin && audio.value->samples() == end - begin;
            if (!ok && soak) {
                std::cerr << "Mismatch at cycle " << pass + 1 << " frame " << i << '\n';
                return 1;
            }
            if (soak) continue;
            const auto stats = executor.statistics();
            std::cout << (sequential ? "sequential" : "seek") << ',' << i << ',' << i * 24 / 30
                      << ',' << actual << ',' << begin << ',' << end << ','
                      << std::chrono::duration_cast<std::chrono::microseconds>((completion ? ready : middle) - start).count() << ','
                      << std::chrono::duration_cast<std::chrono::microseconds>(stop - middle).count()
                      << ',' << stats.opens << ',' << stats.reopens
                      << ',' << stats.seeks << ',' << stats.flushes
                      << ',' << stats.videoFrames << ','
                      << stats.skipPackets << ',' << stats.prefetched << ','
                      << stats.retries << ','
                      << media_source::HardwareDecodeBudget::usage().surfaces << ','
                      << media_source::HardwareDecodeBudget::usage().reservedBytes << ','
                      << checksum(result.pixels.data(), result.pixels.size()) << ','
                      << checksum(reinterpret_cast<const uint8_t*>(result.pcm.data()), result.pcm.size() * sizeof(float))
                      << ',' << ok << ',' << stats.videoHits << ',' << stats.audioReusedSamples
                      << ',' << stats.audioOriginReplays << ',' << stats.audioLocalSeeks << ',' << stats.peakPacketBytes
                      << ',' << stats.fallbacks << ',' << stats.reads << ',' << stats.packetStalls
                      << ',' << stats.packetWaitNs << ',' << (staging ? localVideoBytes() : 0)
                      << ',' << (staging ? result.pixels.size() : 0) << '\n';
            if (!ok) return 1;
        }
        if (soak) {
            PROCESS_MEMORY_COUNTERS_EX memory{};
            DWORD handles = 0;
            if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                                      sizeof(memory)) || !GetProcessHandleCount(GetCurrentProcess(), &handles)) return 1;
            const auto usage = media_source::HardwareDecodeBudget::usage();
            const auto stats = executor.statistics();
            if (stats.fallbacks || (options.hardwareDecode && !usage.pools)) return 1;
            std::cout << pass + 1 << ',' << std::chrono::duration_cast<std::chrono::milliseconds>(
                Clock::now() - started).count() << ',' << memory.PrivateUsage << ',' << handles << ','
                << (options.hardwareDecode ? localVideoBytes() : 0) << ',' << usage.surfaces << ','
                << usage.reservedBytes << ',' << stats.opens << ',' << stats.reopens << ','
                << stats.fallbacks << std::endl;
        }
        if (!soak || pass == cycles - 1) executor.close();
    }
    const auto usage = media_source::HardwareDecodeBudget::usage();
    return usage.pools || usage.reservedBytes || usage.surfaces ? 1 : 0;
}
