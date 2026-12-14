// Exercise the target's actual libmpv and decoder without a network, sound
// server or a display. Run on a test clip, never use this to estimate GPU fps.
#include "mpvprofile.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    std::unique_ptr<mpv_handle, decltype(&mpv_terminate_destroy)> handle(mpv_create(), mpv_terminate_destroy);
    auto *mpv = handle.get();
    if (!mpv) return 1;
    for (auto option : cacheOptions) {
        if (mpv_set_option_string(mpv, option.name, option.value) < 0) {
            std::fprintf(stderr, "Rejected mpv option %s\n", option.name);
            return 1;
        }
    }
    for (auto option : smallArmOptions) {
        if (mpv_set_option_string(mpv, option.name, option.value) < 0) {
            std::fprintf(stderr, "Rejected mpv option %s\n", option.name);
            return 1;
        }
    }
    if (mpv_set_option_string(mpv, "vo", "null") < 0 ||
        mpv_set_option_string(mpv, "ao", "null") < 0 ||
        mpv_set_option_string(mpv, "audio", "no") < 0 ||
        mpv_set_option_string(mpv, "untimed", "yes") < 0 ||
        mpv_set_option_string(mpv, "frames", "30") < 0 || mpv_initialize(mpv) < 0)
        return 1;
    const char *args[] = {"loadfile", argv[1], nullptr};
    if (mpv_command(mpv, args) < 0) return 1;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    int64_t height = 0;
    while (std::chrono::steady_clock::now() < deadline) {
        auto *event = mpv_wait_event(mpv, 1);
        if (event->event_id == MPV_EVENT_PLAYBACK_RESTART)
            mpv_get_property(mpv, "height", MPV_FORMAT_INT64, &height);
        if (event->event_id == MPV_EVENT_END_FILE) {
            auto *end = static_cast<mpv_event_end_file *>(event->data);
            if (height <= 0 || height != std::atoi(argv[2]) || !end || end->reason != MPV_END_FILE_REASON_EOF)
                return 1;
            std::printf("ARM64 libmpv decoded %dp (null output)\n", int(height));
            return 0;
        }
    }
    return 1;
}
