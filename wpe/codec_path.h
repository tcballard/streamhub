#pragma once
#ifdef STREAMHUB_GST_BUNDLE
#include <gst/gst.h>
#endif

namespace web {

#ifdef STREAMHUB_GST_BUNDLE
// GStreamer scans entire directories. Only opt in to the complete set
// staged by bin/provider-apps, never an old or shared plug-in tree.
inline bool completeCodecBundle(const char *plugins) {
    static constexpr const char *files[] = {
        "VERSION", "libgstisomp4.so", "libgstautodetect.so", "libgstaudioparsers.so",
        "libgstaudiofx.so", "libgstadaptivedemux2.so", "libgstmatroska.so",
        "libgstvpx.so", "libgstlibav.so", "libgstpulseaudio.so", nullptr
    };
    if (g_file_test(plugins, G_FILE_TEST_IS_SYMLINK)) return false;
    g_autoptr(GDir) dir = g_dir_open(plugins, 0, nullptr);
    if (!dir) return false;
    unsigned count = 0;
    while (const auto *name = g_dir_read_name(dir)) {
        if (!g_strv_contains(files, name)) return false;
        g_autofree char *file = g_build_filename(plugins, name, nullptr);
        if (g_file_test(file, G_FILE_TEST_IS_SYMLINK) || !g_file_test(file, G_FILE_TEST_IS_REGULAR))
            return false;
        ++count;
    }
    return count == G_N_ELEMENTS(files) - 1;
}
#endif

// Only this process and its WebKit children use the optional codec bundle.
// Never mask a configured path, change the system registry, or keep loading
// plug-ins built for an old GStreamer after a distribution update.
inline void useLocalCodecs() {
#ifdef STREAMHUB_GST_BUNDLE
    if (g_getenv("GST_PLUGIN_PATH") || g_getenv("GST_PLUGIN_PATH_1_0")
        || g_getenv("GST_REGISTRY") || g_getenv("GST_REGISTRY_1_0")) return;
    g_autofree char *exe = g_file_read_link("/proc/self/exe", nullptr);
    if (!exe) return;
    g_autofree char *bin = g_path_get_dirname(exe);
    g_autofree char *prefix = g_path_get_dirname(bin);
    g_autofree char *base = g_build_filename(prefix, "lib", "streamhub", nullptr);
    if (g_file_test(base, G_FILE_TEST_IS_SYMLINK)) return;
    g_autofree char *plugins = g_build_filename(base, "gstreamer-1.0", nullptr);
    if (!completeCodecBundle(plugins)) return;
    g_autofree char *path = g_build_filename(plugins, "VERSION", nullptr);
    g_autofree char *installed = nullptr;
    if (!g_file_get_contents(path, &installed, nullptr, nullptr)) return;

    guint major, minor, micro, nano;
    gst_version(&major, &minor, &micro, &nano);
    g_autofree char *current = g_strdup_printf("%u.%u.%u", major, minor, micro);
    if (g_strcmp0(g_strstrip(installed), current) != 0) return;
    g_autofree char *cache = g_build_filename(g_get_user_cache_dir(), "streamhub", "wpe", nullptr);
    if (g_mkdir_with_parents(cache, 0700)) return;
    g_autofree char *registry = g_build_filename(cache, "gst-registry.bin", nullptr);
    if (!g_setenv("GST_REGISTRY_1_0", registry, FALSE)) return;
    g_setenv("GST_PLUGIN_PATH_1_0", plugins, FALSE);
    g_setenv("GST_PLUGIN_PATH", plugins, FALSE);
#endif
}

} // namespace web
