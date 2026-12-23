#include "DecodeScenarios.hpp"
#include <framework/mlt.h>
#include <chrono>
#include <iostream>
#include <memory>
#include <cstdlib>
#include <string>
#include <array>
#include <string_view>

namespace {
using Clock = std::chrono::steady_clock;

void configure(mlt_producer producer, int cache = 0) {
    auto properties = MLT_PRODUCER_PROPERTIES(producer);
    mlt_service_cache_set_size(MLT_PRODUCER_SERVICE(producer), "producer_avformat", 8);
    mlt_properties_set_int(properties, "cache", cache);
    mlt_properties_set_int(properties, "threads", 1);
    mlt_properties_set_int(properties, "mute_on_pause", 0);
    mlt_properties_set_int(properties, "seek_threshold", 64);
    mlt_producer_set_speed(producer, 1);
}

using Producer = std::unique_ptr<mlt_producer_s, decltype(&mlt_producer_close)>;
using Frame = std::unique_ptr<mlt_frame_s, decltype(&mlt_frame_close)>;

// Build a genuine overlap graph, optimise it, then pull each cut before
// compositing. Count only the source fetches, as in the Heisenberg batch.
int overlap(mlt_profile profile, const char* path, int count) {
    std::cout << "layers,request,target,layer,clone,video_us,image_hash\n";
    auto requests = decodeTargets(count);
    for (int layers : {1, 2, 4, 8}) {
        Producer parent(mlt_factory_producer(profile, "avformat", path), mlt_producer_close);
        std::unique_ptr<mlt_tractor_s, decltype(&mlt_tractor_close)> graph(mlt_tractor_new(), mlt_tractor_close);
        if (!parent || !graph) return 2;
        configure(parent.get());
        std::vector<Producer> cuts;
        for (int i = 0; i < layers; ++i) {
            cuts.emplace_back(mlt_producer_cut(parent.get(), i * 30, i * 30 + 89), mlt_producer_close);
            if (!cuts.back() || mlt_tractor_set_track(graph.get(), cuts.back().get(), i)) return 2;
            mlt_producer_set_speed(cuts.back().get(), 1);
        }
        mlt_producer_optimise(mlt_tractor_producer(graph.get()));
        if (mlt_properties_get_int(MLT_PRODUCER_PROPERTIES(parent.get()), "_clones") < layers - 1) {
            std::cerr << "MLT did not allocate the requested clone pool" << std::endl;
            return 2;
        }
        std::array<int, 8> clones{};
        for (int i = 0; i < layers; ++i) {
            clones[i] = mlt_properties_get_int(MLT_PRODUCER_PROPERTIES(cuts[i].get()), "_clone");
            // Multiple cuts can reference one clone after optimisation.
            // Record MLT's assignment verbatim and keep all pulls serial.
            if (clones[i] < 0 || (i > 0 && !clones[i])) return 2;
            if (clones[i] > 0) {
                const auto key = "_clone." + std::to_string(clones[i] - 1);
                auto clone = static_cast<mlt_producer>(mlt_properties_get_data(
                    MLT_PRODUCER_PROPERTIES(parent.get()), key.c_str(), nullptr));
                if (!clone) return 2;
                configure(clone);
            }
        }
        for (size_t n = 0; n < requests.size(); ++n) {
            const int target = requests[n] % 90;
            std::array<uint8_t*, 8> pixels{};
            std::vector<Frame> held;
            held.reserve(layers);
            auto start = Clock::now();
            for (int i = 0; i < layers; ++i) {
                auto cut = cuts[i].get();
                if (mlt_producer_position(cut) != target && mlt_producer_seek(cut, target)) return 1;
                mlt_frame raw = nullptr;
                int status = mlt_service_get_frame(MLT_PRODUCER_SERVICE(cut), &raw, 0);
                held.emplace_back(raw, mlt_frame_close);
                if (status || !raw) return 1;
                auto props = MLT_FRAME_PROPERTIES(raw);
                mlt_properties_set_int(props, "consumer.scrub_keyframe", 0);
                int w = 160, h = 90;
                mlt_image_format format = mlt_image_yuv420p;
                if (mlt_frame_get_image(raw, &pixels[i], &format, &w, &h, 0) || !pixels[i] ||
                    w != 160 || h != 90 || format != mlt_image_yuv420p ||
                    mlt_properties_get_int(props, "get_image_error") || mlt_properties_get_int(props, "test_image") ||
                    mlt_properties_get_int(props, "avformat.conceal_error")) return 1;
            }
            const auto us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
            for (int i = 0; i < layers; ++i)
                std::cout << layers << ',' << n << ',' << target << ',' << i << ',' << clones[i] << ','
                          << us << ',' << checksum(pixels[i], 160 * 90 * 3 / 2) << '\n';
        }
    }
    return 0;
}

struct Factory {
    ~Factory() { mlt_factory_close(); }
};
}

int main(int argc, char** argv) {
    if (argc < 2 || !mlt_factory_init(std::getenv("MLT_REPOSITORY"))) return 2;
    Factory factory;
    std::unique_ptr<mlt_profile_s, decltype(&mlt_profile_close)> profile(
        mlt_profile_init("atsc_1080p_30"), mlt_profile_close);
    if (!profile) return 2;
    profile->is_explicit = 1;
    profile->colorspace = mlt_colorspace_bt601;
    profile->width = 160;
    profile->height = 90;
    profile->frame_rate_num = 30;
    profile->frame_rate_den = 1;
    if (argc > 3 && std::string_view(argv[3]) == "overlap")
        return overlap(profile.get(), argv[1], std::stoi(argv[2]));
    std::cout << "phase,target,video_us,audio_us,image_hash,rate,channels,samples,format,audio_hash,valid\n";
    int failures = 0;
    for (bool sequential : {true, false}) {
        std::unique_ptr<mlt_producer_s, decltype(&mlt_producer_close)> producer(
            mlt_factory_producer(profile.get(), "avformat", argv[1]), mlt_producer_close);
        if (!producer) return 2;
        configure(producer.get(), argc > 3 && std::string_view(argv[3]) == "mlt-cache" ? 16 : 0);
        if (mlt_service_cache_get_size(MLT_PRODUCER_SERVICE(producer), "producer_avformat") != 8) return 2;
        auto targets = decodeTargets(argc > 2 ? std::stoi(argv[2]) : 0);
        if (sequential) {
            targets.clear();
            for (int i = 0; i < 300; ++i) targets.push_back(i);
        }
        for (int i : targets) {
            auto start = Clock::now();
            if (mlt_producer_position(producer.get()) != i && mlt_producer_seek(producer.get(), i)) return 1;
            mlt_frame raw = nullptr;
            const int status = mlt_service_get_frame(MLT_PRODUCER_SERVICE(producer.get()), &raw, 0);
            std::unique_ptr<mlt_frame_s, decltype(&mlt_frame_close)> frame(raw, mlt_frame_close);
            if (status || !frame) return 1;
            auto props = MLT_FRAME_PROPERTIES(raw);
            mlt_properties_set_int(props, "consumer.scrub_keyframe", 0);
            int width = 160, height = 90;
            mlt_image_format format = mlt_image_yuv420p;
            uint8_t* image = nullptr;
            const int imageError = mlt_frame_get_image(raw, &image, &format, &width, &height, 0);
            auto middle = Clock::now();
            int rate = 44100, channels = 1, samples = 1470;
            void* audio = nullptr;
            mlt_audio_format type = mlt_audio_f32le;
            const int audioError = mlt_frame_get_audio(raw, &audio, &type, &rate, &channels, &samples);
            auto stop = Clock::now();
            bool ok = !imageError && image && width == 160 && height == 90 && format == mlt_image_yuv420p
                && !audioError && audio && samples == 1470 && channels == 1 && rate == 44100
                && (type == mlt_audio_f32le || type == mlt_audio_float)
                && !mlt_properties_get_int(props, "get_image_error")
                && !mlt_properties_get_int(props, "test_image")
                && !mlt_properties_get_int(props, "test_audio")
                && !mlt_properties_get_int(props, "avformat.conceal_error");
            if (!ok) ++failures;
            std::cout << (sequential ? "sequential" : "seek") << ',' << i << ','
                      << std::chrono::duration_cast<std::chrono::microseconds>(middle - start).count() << ','
                      << std::chrono::duration_cast<std::chrono::microseconds>(stop - middle).count() << ','
                      << (ok ? checksum(image, width * height * 3 / 2) : 0) << ',' << rate << ','
                      << channels << ',' << samples << ',' << type << ','
                      << (ok
                            ? checksum(static_cast<uint8_t*>(audio), samples * channels * 4) : 0)
                      << ',' << ok << '\n';
        }
    }
    return failures ? 1 : 0;
}
