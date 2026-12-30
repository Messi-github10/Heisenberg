#include <framework/mlt.h>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

int main(int argc, char** argv) {
    if (argc != 7 || !mlt_factory_init(std::getenv("MLT_REPOSITORY"))) return 2;
    auto profile = mlt_profile_init("atsc_1080p_30");
    if (!profile) return 2;
    profile->is_explicit = 1;
    profile->width = std::atoi(argv[5]);
    profile->height = std::atoi(argv[6]);
    profile->frame_rate_num = 30;
    profile->frame_rate_den = 1;
    profile->display_aspect_num = profile->width;
    profile->display_aspect_den = profile->height;
    profile->colorspace = mlt_colorspace_bt709;
    auto source = mlt_factory_producer(profile, "loader", argv[1]);
    auto sink = mlt_factory_consumer(profile, "avformat", argv[2]);
    if (!source || !sink) return 2;
    mlt_producer_set_in_and_out(source, 0, std::atoi(argv[4]) - 1);
    mlt_properties_set_int(MLT_PRODUCER_PROPERTIES(source), "threads", 1);
    mlt_producer_set_speed(source, 1);
    auto props = MLT_CONSUMER_PROPERTIES(sink);
    for (auto option : {"f=mp4", "vcodec=libx264", "acodec=aac", "pix_fmt=yuv420p", "frequency=48000", "channels=2",
                        "ab=192k", "threads=1", "crf=18", "preset=medium", "g=60", "bf=3"})
        mlt_properties_parse(props, option);
    mlt_properties_set_int(props, "real_time", std::atoi(argv[3]));
    if (mlt_consumer_connect(sink, MLT_PRODUCER_SERVICE(source))) return 2;
    const auto start = std::chrono::steady_clock::now();
    if (mlt_consumer_start(sink)) return 1;
    while (!mlt_consumer_is_stopped(sink)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    mlt_consumer_stop(sink);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    std::cout << "MLT " << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count() << ' '
              << mlt_properties_get_int(props, "buffer") << ' ' << mlt_properties_get_int(props, "prefill")
              << std::endl;
    mlt_consumer_close(sink);
    mlt_producer_close(source);
    mlt_profile_close(profile);
    mlt_factory_close();
    return 0;
}
