// The desktop entries can raise a running player without mapping another
// browser, Qt Quick or libmpv. On a miss, exec the real player in this PID.
#include "../wpe/profile_owner.h"
#ifdef STREAMHUB_CUSTOM_ACTIVATION
#include "../wpe/custom_provider.h"
#endif

#include <gio/gio.h>
#include <csignal>
#include <cstdio>
#include <cstring>

namespace {

enum class Result { Start, Activated, Unconfirmed };

Result activateNative(bool youtube) {
    // Match main.cpp's isolated tests. Never start a session bus or contact
    // a real player on behalf of a screenshot or benchmark.
    if (!g_getenv("DBUS_SESSION_BUS_ADDRESS") || g_getenv("STREAMHUB_BENCH_FILE")
        || g_getenv("OMARCHY_LOOK_SCREENSHOT") || !g_strcmp0(g_getenv("QT_QPA_PLATFORM"), "offscreen"))
        return Result::Start;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!bus) return Result::Start;
    g_dbus_connection_set_exit_on_close(bus, false);
    g_autoptr(GError) error = nullptr;
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(bus,
        "org.mpris.MediaPlayer2.streamhub", "/org/mpris/MediaPlayer2",
        "org.omarchy.StreamHub", "ActivateApp", g_variant_new("(bb)", youtube, FALSE),
        G_VARIANT_TYPE_UNIT, G_DBUS_CALL_FLAGS_NO_AUTO_START, 1600, nullptr, &error);
    if (reply) return Result::Activated;
    // A late reply is ambiguous. Do not replay the request. The full
    // player handles legacy owners only on a confirmed method miss.
    if (g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN)
        || g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER)
        || g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD))
        return Result::Start;
    return Result::Unconfirmed;
}

bool activateProvider(const web::Site *site, [[maybe_unused]] const char *id) {
    const auto *runtime = g_getenv("XDG_RUNTIME_DIR");
    if (!runtime || !*runtime) return false;
    g_autofree char *profile = g_build_filename(g_get_user_data_dir(), "streamhub", "wpe", "data", nullptr);
    const auto *token = g_getenv("XDG_ACTIVATION_TOKEN");
#ifdef STREAMHUB_CUSTOM_ACTIVATION
    if (!site) return web::ProfileOwner::activateSaved(profile, runtime, id, token ? token : "");
#endif
    return web::ProfileOwner::activateExisting(profile, runtime, site, token ? token : "");
}

} // namespace

int main(int argc, char **argv) {
    const bool hub = argc == 2 && !std::strcmp(argv[1], "--hub");
    const bool youtube = argc == 2 && !std::strcmp(argv[1], "--youtube");
    const char *id = argc == 3 && !std::strcmp(argv[1], "--provider") ? argv[2] : "";
    const auto *site = web::provider(id);
    if (!hub && !youtube && !site && !web::customId(id)) {
        std::fputs("Usage: streamhub-open --hub | --youtube | --provider ID\n", stderr);
        return 2;
    }
    const auto previous = std::signal(SIGPIPE, SIG_IGN);
    if (hub || youtube) {
        const auto result = activateNative(youtube);
        if (result == Result::Activated) return 0;
        if (result == Result::Unconfirmed) {
            std::fputs("StreamHub did not confirm activation\n", stderr);
            return 1;
        }
    } else if (activateProvider(site, id)) {
        return 0;
    }
    if (previous != SIG_ERR) std::signal(SIGPIPE, previous);

    // Keep the matching installer prefix even when launched via a symlink.
    // The player rechecks its owner, closing the race with another launch.
    g_autofree char *self = g_file_read_link("/proc/self/exe", nullptr);
    if (!self) return 1;
    g_autofree char *dir = g_path_get_dirname(self);
    const char *program = hub ? "streamhub" : youtube ? "streamhub-youtube" : "streamhub-wpe";
    g_autofree char *target = g_build_filename(dir, program, nullptr);
    if (hub || youtube) execl(target, target, static_cast<char *>(nullptr));
    // On a miss WPE resolves the ID again before creating any window.
    else execl(target, target, "--provider", id, static_cast<char *>(nullptr));
    std::perror("Cannot start the matching StreamHub player");
    return 1;
}
