// streamhub-wpe — Lightweight native Wayland WPE WebKit kiosk runtime for StreamHub.
// DRM playback still requires a compatible CDM, codecs and provider support.

#include <glib.h>
#include <glib-unix.h>
#include <wpe/webkit.h>
#include <wpe/wpe-platform.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include "navigation.h"
#include "browser_controls.h"
#include "history_focus.h"
#include "document_start.h"
#include "iplayer.h"
#include "profile_owner.h"
#include "custom_provider.h"
#include "codec_path.h"
#include "initial_load.h"
#ifdef STREAMHUB_WPE_ACTIVATION
#include "wayland_activation.h"
#endif

#ifdef STREAMHUB_WPE_IDLE
#include "wayland_idle.h"
#endif

namespace {

// The failing address may contain session information. Never interpolate it
// into the error page. The native launcher holds the retry target.
constexpr const char *kLoadFailed = R"HTML(
<!doctype html><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>StreamHub</title>
<style>
body { margin:0; display:grid; place-items:center; height:100vh; background:#17191d;
       color:#f5f5f5; text-align:center; font:clamp(17px,2.1vw,24px) sans-serif }
main { padding:1em }
h1 { font-size:1.4em }
a { display:inline-block; text-decoration:none; font:inherit; padding:.65em 1.5em;
    color:#17191d; background:#f5f5f5; line-height:1.45 }
a:focus-visible { outline:3px solid #9bd1ff; outline-offset:4px }
</style>
<main><h1>Couldn’t load this page</h1>
<a role="button" href="about:blank#streamhub-retry" autofocus>Retry</a></main>
)HTML";

struct AppState {
    GMainLoop *loop = nullptr;
    WebKitWebView *webView = nullptr;
    bool htmlFullscreen = false;
    bool touch = false;
    web::EdgeBack swipe;
    web::InitialLoad initial;
    bool failed = false;
    bool diagnostic = false;
    bool loadFailed = false;
    const char *expected = nullptr;
    std::string retryUrl;
    bool alternate = false;

    // The previous Retry link can remain focused until the replacement
    // commits. A second Select must not navigate away from that request.
    bool handlingRetry() const { return !retryUrl.empty() || initial.retrying(); }

    void showRetry(const char *address, bool stopLoading = false) {
        // Copy the explicit Retry target before stop_loading can deliver a
        // synchronous cancellation. Keep that address private to the launcher.
        retryUrl = initial.retryAddress(address);
        if (stopLoading) webkit_web_view_stop_loading(webView);
        alternate = true;
        webkit_web_view_load_alternate_html(webView, kLoadFailed, retryUrl.c_str(), nullptr);
    }

    void retry() {
        // location.reload() can just redisplay WebKit's local substitute
        // document when the previous navigation never committed.
        if (retryUrl.empty()) return;
        const auto address = std::exchange(retryUrl, {});
        alternate = false;
        initial.retry(address);
        webkit_web_view_load_uri(webView, address.c_str());
    }
};

// The sandboxed WebProcess cannot see the launcher's private temporary
// directory. Give the ephemeral page only the small test clip, never access
// to the directory or the user's files. Base64 has no HTML delimiters.
constexpr const char *kMediaCheck = R"HTML(
<!doctype html><meta charset="utf-8"><video muted playsinline style="width:100%"></video>
<script>
const v = document.querySelector("video")
const data = atob(")HTML";
constexpr const char *kMediaCheckEnd = R"HTML(")
const bytes = Uint8Array.from(data, c => c.charCodeAt(0))
const clip = URL.createObjectURL(new Blob([bytes], {type: "video/mp4"}))
const supports = type => !!window.MediaSource && MediaSource.isTypeSupported(type)
const info = " mse-h264=" + supports('video/mp4; codecs="avc1.42E01E"')
           + " mse-aac=" + supports('audio/mp4; codecs="mp4a.40.2"')
let done = false
function finish(result) {
    if (done) return
    done = true
    URL.revokeObjectURL(clip)
    document.title = result + info
}
v.addEventListener("error", () => finish("FAIL media-error=" + (v.error ? v.error.code : 0)))
v.addEventListener("timeupdate", () => {
    if (v.currentTime >= 2 && v.videoWidth > 0 && v.videoHeight > 0)
        finish("PASS " + v.videoWidth + "x" + v.videoHeight + " played=" + v.currentTime.toFixed(2) + "s")
})
v.src = clip
v.play().catch(() => finish("FAIL play"))
setTimeout(() => finish("FAIL timeout"), 15000)
</script>
)HTML";

void onViewClosed(WPEView * /*view*/, gpointer userData) {
    auto *st = static_cast<AppState *>(userData);
    if (st && st->loop)
        g_main_loop_quit(st->loop);
}

gboolean onEnterFullscreen(WebKitWebView * /*view*/, gpointer userData) {
    auto *st = static_cast<AppState *>(userData);
    if (st)
        st->htmlFullscreen = true;
    return FALSE;
}

gboolean onLeaveFullscreen(WebKitWebView * /*view*/, gpointer userData) {
    auto *st = static_cast<AppState *>(userData);
    if (st)
        st->htmlFullscreen = false;
    return FALSE;
}

gboolean onViewEvent(WPEView *view, WPEEvent *event, gpointer userData) {
    auto *st = static_cast<AppState *>(userData);
    if (!st || !event)
        return FALSE;

    const auto type = wpe_event_get_event_type(event);
    guint key = 0;
    unsigned modifiers = 0;
    if (type == WPE_EVENT_KEYBOARD_KEY_DOWN) {
        key = wpe_event_keyboard_get_keyval(event);
        modifiers = wpe_event_get_modifiers(event);
    } else if (st->touch && (type == WPE_EVENT_TOUCH_DOWN || type == WPE_EVENT_TOUCH_MOVE
                            || type == WPE_EVENT_TOUCH_UP || type == WPE_EVENT_TOUCH_CANCEL)) {
        double x = 0, y = 0;
        bool back = false;
        wpe_event_get_position(event, &x, &y);
        if (!st->swipe.event(type, wpe_event_touch_get_sequence_id(event),
                             wpe_event_get_time(event), x, y, back)) return FALSE;
        if (!back) return TRUE;
        key = WPE_KEY_Back;
    } else return FALSE;
    if (st->handlingRetry() && (key == WPE_KEY_Return || key == WPE_KEY_KP_Enter || key == WPE_KEY_space)) {
        st->retry();
        return TRUE;
    }
    const bool history = webkit_web_view_can_go_back(st->webView);
    switch (web::action(key, modifiers, st->htmlFullscreen, history)) {
    case web::Action::LeaveVideo:
        webkit_web_view_evaluate_javascript(st->webView,
            "if (document.fullscreenElement) document.exitFullscreen()", -1,
            nullptr, nullptr, nullptr, nullptr, nullptr);
        break;
    case web::Action::ToggleFullscreen:
        if (auto *top = wpe_view_get_toplevel(view)) {
            if (wpe_toplevel_get_state(top) & WPE_TOPLEVEL_STATE_FULLSCREEN)
                wpe_toplevel_unfullscreen(top);
            else wpe_toplevel_fullscreen(top);
        }
        break;
    case web::Action::Pass: return FALSE;
    case web::Action::Quit: g_main_loop_quit(st->loop); break;
    case web::Action::Back:
        if (history) webkit_web_view_go_back(st->webView);
        break;
    case web::Action::Forward:
        if (webkit_web_view_can_go_forward(st->webView)) webkit_web_view_go_forward(st->webView);
        break;
    case web::Action::Reload:
        if (st->handlingRetry()) st->retry();
        else webkit_web_view_reload(st->webView);
        break;
    }
    return TRUE;
}

WebKitWebView *onCreateWebView(WebKitWebView *webView, WebKitNavigationAction *action, gpointer /*userData*/) {
    // Open target="_blank" popups in the same view so sign-in flows stay borderless.
    if (action) {
        WebKitURIRequest *req = webkit_navigation_action_get_request(action);
        if (req) {
            const char *uri = webkit_uri_request_get_uri(req);
            if (uri && *uri)
                webkit_web_view_load_uri(webView, uri);
        }
    }
    return nullptr;
}

void printUsage(const char *argv0) {
    std::fprintf(stderr,
                 "Usage: %s --provider ID [--fullscreen]\n"
                 "       ID selects a built-in or an enabled custom service\n"
                 "       --list-providers lists built-in launcher IDs, Wayland IDs and names\n"
                 "       [--fullscreen] [--title NAME] <url>|--url-stdin\n"
                 "       --media-check reads clip.mp4 from the working directory\n"
                 "       --site-check ID opens a signed-out landing page\n",
                 argv0);
    std::fprintf(stderr, "Provider IDs:");
    for (const auto &site : web::sites)
        if (site.standalone) std::fprintf(stderr, " %s", site.id);
    std::fprintf(stderr, "\nYouTube is available for --site-check only.\n");
}

// Some command-line launches have no xdg startup token. Ask the current
// compositor for this exact window, without exposing any page state or
// forwarding a user-supplied string to a shell.
bool presentWindow(const std::string &appId) {
    const auto pid = std::to_string(getpid());
    auto launch = [](const char *tool, const char *command, const char *argument, const char *target) {
        auto flags = static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
                                                    G_SUBPROCESS_FLAGS_STDERR_SILENCE);
        auto *child = g_subprocess_new(flags, nullptr, tool, command, argument, target, nullptr);
        if (!child) return false;
        g_object_unref(child);
        return true;
    };
    if (g_getenv("SWAYSOCK") && launch("swaymsg", "-q", ("[pid=" + pid + "]").c_str(), "focus"))
        return true;
    if (g_getenv("HYPRLAND_INSTANCE_SIGNATURE") &&
        launch("hyprctl", "dispatch", "focuswindow", ("pid:" + pid).c_str()))
        return true;
    return launch("wlrctl", "toplevel", "focus", ("app_id:" + appId).c_str());
}

bool lowMemory() {
    std::ifstream input("/proc/meminfo");
    std::string key;
    unsigned kib = 0;
    return input >> key >> kib && key == "MemTotal:" && kib && kib <= 2500 * 1024;
}

} // namespace

int main(int argc, char **argv) {
    bool fullscreen = false;
    bool mediaCheck = false;
    bool siteCheck = false;
    bool stdinUrl = false;
    bool stdinActivate = false;
    bool customTitle = false;
    const char *providerId = nullptr;
    const web::Site *provider = nullptr;
    web::Site customSite{};
    std::string title = "StreamHub";
    std::string url;
    std::string probe;
    auto invalid = [&] { printUsage(argv[0]); return 2; };
    if (argc == 2 && std::strcmp(argv[1], "--list-providers") == 0) {
        for (const auto &site : web::sites)
            if (site.standalone)
                g_print("%s\t%s\t%s\n", site.id, site.appId().c_str(), site.name);
        return 0;
    }

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--fullscreen" || arg == "-f") {
            fullscreen = true;
        } else if ((arg == "--title" || arg == "-t") && i + 1 < argc && !customTitle && argv[i + 1][0] != '-') {
            customTitle = true;
            title = argv[++i];
        } else if (arg == "--provider" && !providerId && i + 1 < argc) {
            providerId = argv[++i];
        } else if (arg == "--media-check" && !mediaCheck) {
            mediaCheck = true;
        } else if (arg == "--site-check" && !siteCheck) {
            siteCheck = true;
        } else if (arg == "--url-stdin" && !stdinUrl) {
            stdinUrl = true;
        } else if (arg == "--activate-stdin" && !stdinActivate) {
            stdinActivate = true;
        } else if (argc == 2 && (arg == "--help" || arg == "-h")) {
            printUsage(argv[0]);
            return 0;
        } else if (!arg.empty() && arg.front() != '-' && url.empty()) {
            url = arg;
        } else return invalid();
    }
    if (stdinActivate && !providerId) return invalid();
    if (providerId) {
        if (siteCheck || mediaCheck || stdinUrl || !url.empty() || customTitle) return invalid();
        provider = web::provider(providerId);
        if (provider) {
            title = provider->name;
            url = provider->url;
        } else {
            if (!web::customId(providerId)) return invalid();
            if (!web::custom::resolve(providerId, title, url)) {
                g_printerr("StreamHub: check the saved service in Settings.\n");
                return 2;
            }
            // These strings remain owned by main for the full window lifetime.
            customSite = {providerId, url.c_str(), title.c_str()};
            provider = &customSite;
        }
    }

    if (stdinUrl) {
        char line[8192];
        if (siteCheck || mediaCheck || !url.empty() || !std::fgets(line, sizeof line, stdin)
            || !std::strchr(line, '\n')) {
            g_printerr("streamhub-wpe: expected one web address on stdin\n");
            return 2;
        }
        url = g_strchomp(line);
        GUri *parsed = g_uri_parse(line, G_URI_FLAGS_NONE, nullptr);
        const char *host = parsed ? g_uri_get_host(parsed) : nullptr;
        const bool valid = host && *host && (g_str_has_prefix(line, "https://") || g_str_has_prefix(line, "http://"));
        if (parsed) g_uri_unref(parsed);
        if (!valid) {
            g_printerr("streamhub-wpe: invalid web address\n");
            return 2;
        }
    } else if (siteCheck) {
        const auto endpoint = web::probeUrl(url);
        if (mediaCheck || !endpoint) {
            printUsage(argv[0]);
            return 2;
        }
        url = endpoint;
        fullscreen = true;
    } else if (mediaCheck) {
        if (!url.empty() || !g_file_test("clip.mp4", G_FILE_TEST_IS_REGULAR)) {
            g_printerr("streamhub-wpe: --media-check needs a local clip.mp4 and no URL\n");
            return 2;
        }
        GMappedFile *file = g_mapped_file_new("clip.mp4", FALSE, nullptr);
        const gsize size = file ? g_mapped_file_get_length(file) : 0;
        if (!size || size > 4 * 1024 * 1024) {
            if (file) g_mapped_file_unref(file);
            g_printerr("streamhub-wpe: expected a readable, non-empty clip up to 4 MiB\n");
            return 2;
        }
        auto *encoded = g_base64_encode(reinterpret_cast<const guchar *>(g_mapped_file_get_contents(file)), size);
        g_mapped_file_unref(file);
        probe = kMediaCheck;
        probe += encoded;
        g_free(encoded);
        probe += kMediaCheckEnd;
    } else if (url.empty()) {
        printUsage(argv[0]);
        return 1;
    }

    // WPE 2.54 derives the Wayland app ID from a valid GApplication ID.
    // A bare executable name becomes a path hash the TV remote cannot match.
    const std::string appId = provider ? provider->appId() : "org.omarchy.streamhub-wpe";
    g_set_prgname(appId.c_str());
    g_set_application_name(provider ? provider->name : "StreamHub");

    web::useLocalCodecs();
    const bool diagnostic = mediaCheck || siteCheck;
    // With Mesa explicitly forced to software, WPE's GL video sink can
    // lose the paused frame when a page moves the player between views.
    // Keep the normal sink on hardware and honour any explicit WPE choice.
    if (!g_strcmp0(g_getenv("LIBGL_ALWAYS_SOFTWARE"), "1"))
        g_setenv("WEBKIT_GST_DISABLE_GL_SINK", "1", FALSE);
    // On the j42d, Skia composition advances the media clock while the
    // GX6450 rejects the draw. The alternative compositor shows the full
    // test pattern with the same GPU driver. Respect an explicit override.
    bool j42d = false;
    std::ifstream model("/proc/device-tree/model", std::ios::binary);
    std::string deviceName;
    std::getline(model, deviceName, '\0');
    web::Form detected = web::hardwareForm(deviceName);
    std::ifstream compatible("/proc/device-tree/compatible", std::ios::binary);
    for (std::string board; std::getline(compatible, board, '\0');) {
        if (board == "apple,j42d") {
            j42d = true;
            detected = web::Form::TV;
            g_setenv("WEBKIT_USE_SKIA_FOR_COMPOSITION", "0", FALSE);
            break;
        }
        const auto found = web::hardwareForm(board);
        if (found != web::Form::Desktop) detected = found;
    }

    // WPE can silently fall back to a headless display if no compositor is
    // available. A normal player must be able to show a window before it
    // asks the current profile owner to stop.
    WPEDisplay *display = nullptr;
    auto prepareDisplay = [&]() {
        if (!display) display = wpe_display_get_default(); // borrowed
        if (!display) return false;
        if (diagnostic) return true;
#if defined(STREAMHUB_WPE_IDLE) || defined(STREAMHUB_WPE_ACTIVATION)
        if (!WPE_IS_DISPLAY_WAYLAND(display)) return false;
        auto *native = wpe_display_wayland_get_wl_display(WPE_DISPLAY_WAYLAND(display));
        return native && !wl_display_get_error(native);
#else
        return g_strcmp0(G_OBJECT_TYPE_NAME(display), "WPEDisplayWayland") == 0;
#endif
    };

    web::ProfileOwner owner;
    owner.beforeHandoff = prepareDisplay;
    std::string startupToken;
    bool activateOnMap = false;
    bool released = false;
    g_autofree char *dataDir = nullptr;
    g_autofree char *cacheDir = nullptr;
    if (const char *value = g_getenv("XDG_ACTIVATION_TOKEN")) {
        if (!diagnostic && web::ProfileOwner::validToken(value)) startupToken = value;
        g_unsetenv("XDG_ACTIVATION_TOKEN");
    }
    if (!diagnostic) {
        activateOnMap = !startupToken.empty();
        // A closing owner can disappear after a second launch opens its FIFO.
        std::signal(SIGPIPE, SIG_IGN);
        dataDir = g_build_filename(g_get_user_data_dir(), "streamhub", "wpe", "data", nullptr);
        cacheDir = g_build_filename(g_get_user_cache_dir(), "streamhub", "wpe", "cache", nullptr);
        switch (owner.acquire(dataDir, g_get_user_runtime_dir(), provider, startupToken)) {
        case web::ProfileOwner::Result::Activated: return 0;
        case web::ProfileOwner::Result::Primary: break;
        case web::ProfileOwner::Result::NotReady:
            g_printerr("StreamHub: no connected Wayland display.\n");
            return 1;
        case web::ProfileOwner::Result::Busy:
            g_printerr("StreamHub: the web player is busy. Try again.\n");
            return 1;
        case web::ProfileOwner::Result::Error:
            g_printerr("StreamHub: cannot open the web player profile.\n");
            return 1;
        }
        owner.onStop = [&] { released = true; };
        owner.onActivate = [&](const std::string &value) {
            startupToken = value;
            activateOnMap = true;
        };
    }

    const auto form = web::formFactor(g_getenv("STREAMHUB_FORM_FACTOR"), g_getenv("OMARCHY_FORM_FACTOR"), detected);
    const bool constrained = j42d || lowMemory();
    const bool television = form == web::Form::TV || (!provider && fullscreen && !web::touch(form));
    fullscreen = fullscreen || web::fillsScreen(form);

    if (!prepareDisplay()) {
        std::fprintf(stderr, "streamhub-wpe: no connected WPE display\n");
        return 1;
    }

    // Unlike the Hub child, a standalone app may be launched from a
    // terminal or system journal. Never forward provider or media output.
    if (provider && (!std::freopen("/dev/null", "w", stdout)
                     || !std::freopen("/dev/null", "w", stderr))) return 1;

    // Retain ordinary disk caching and authentication on small devices,
    // without holding entire previously visited programmes in RAM.
    if (constrained) webkit_web_context_set_cache_model(webkit_web_context_get_default(),
                                                       WEBKIT_CACHE_MODEL_DOCUMENT_BROWSER);
    WebKitNetworkSession *session;
    if (diagnostic) {
        session = webkit_network_session_new_ephemeral();
    } else {
        if (g_mkdir_with_parents(cacheDir, 0700)) return 1;
        session = webkit_network_session_new(dataDir, cacheDir);
        WebKitCookieManager *cookies = webkit_network_session_get_cookie_manager(session);
        gchar *cookieFile = g_build_filename(dataDir, "cookies.sqlite", nullptr);
        webkit_cookie_manager_set_persistent_storage(cookies, cookieFile, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
        webkit_cookie_manager_set_accept_policy(cookies, WEBKIT_COOKIE_POLICY_ACCEPT_ALWAYS);
        g_free(cookieFile);
    }

    WebKitUserContentManager *ucm = webkit_user_content_manager_new();
    auto inject = [ucm](const char *source) {
        WebKitUserScript *script = webkit_user_script_new(
            source, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, nullptr, nullptr);
        webkit_user_content_manager_add_script(ucm, script);
        webkit_user_script_unref(script);
    };
    if (!provider && !diagnostic) inject(web::kInitScript);
    if (const auto *layout = web::iPlayerLayout(providerId, diagnostic)) inject(layout);
    if (!diagnostic && (television || !provider)) inject(web::kTvPlayback);
    if (!diagnostic && television) {
        inject(web::kTvMediaKeys);
        auto *focus = webkit_user_script_new_for_world(web::kTvVisibleFocus, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, "org.omarchy.StreamHub.Focus", nullptr, nullptr);
        webkit_user_content_manager_add_script(ucm, focus);
        webkit_user_script_unref(focus);
    }
    if (fullscreen) {
        auto *focus = webkit_user_style_sheet_new(
            ":focus-visible{outline:3px solid Highlight!important;outline-offset:2px!important}"
            "tp-yt-paper-dialog [data-streamhub-ring]"
            "{outline:3px solid #4189ef!important;outline-offset:-3px!important}",
            WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES, WEBKIT_USER_STYLE_LEVEL_USER, nullptr, nullptr);
        webkit_user_content_manager_add_style_sheet(ucm, focus);
        webkit_user_style_sheet_unref(focus);
    }

    WebKitSettings *settings = webkit_settings_new();
    // Directional focus for the TV remote. Preserve the default scroll
    // behaviour in desktop windows.
    if (television) webkit_settings_set_enable_spatial_navigation(settings, TRUE);
    if (constrained) webkit_settings_set_enable_page_cache(settings, FALSE);
    webkit_settings_set_enable_fullscreen(settings, TRUE);
    webkit_settings_set_enable_write_console_messages_to_stdout(settings, FALSE);
    webkit_settings_set_enable_encrypted_media(settings, TRUE);
    webkit_settings_set_enable_mediasource(settings, TRUE);
    webkit_settings_set_enable_media_stream(settings, FALSE);
    webkit_settings_set_enable_webrtc(settings, FALSE);
    webkit_settings_set_media_playback_requires_user_gesture(settings, FALSE);
    webkit_settings_set_enable_smooth_scrolling(settings, !television);
    webkit_settings_set_enable_javascript(settings, TRUE);
    // A gesture may open a sign-in window in the same view. A popup
    // started by an idle page should not replace a standalone provider.
    webkit_settings_set_javascript_can_open_windows_automatically(settings, !provider && !diagnostic);
    webkit_settings_set_enable_developer_extras(settings, FALSE);

    auto *webView = WEBKIT_WEB_VIEW(g_object_new(
        WEBKIT_TYPE_WEB_VIEW,
        "display", display,
        "network-session", session,
        "user-content-manager", ucm,
        "settings", settings,
        nullptr));

    WebKitColor black{0.0, 0.0, 0.0, 1.0};
    webkit_web_view_set_background_color(webView, &black);

    AppState state;
    state.loop = g_main_loop_new(nullptr, FALSE);
    state.webView = webView;
    state.touch = web::touch(form);
    state.diagnostic = diagnostic;
    state.failed = state.diagnostic;
    state.expected = siteCheck ? url.c_str() : nullptr;
    web::BrowserControls controls;
    if (television && !diagnostic) {
        controls.watch(webView, appId, state.htmlFullscreen);
        web::watchHistoryFocus(webView);
    }

    g_signal_connect(webView, "load-failed", G_CALLBACK(+[](WebKitWebView *view, WebKitLoadEvent stage,
            const char *uri, GError *error, gpointer data) -> gboolean {
        auto *st = static_cast<AppState *>(data);
        if (!st->diagnostic && (g_error_matches(error, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_CANCELLED)
            || g_error_matches(error, WEBKIT_POLICY_ERROR, WEBKIT_POLICY_ERROR_FRAME_LOAD_INTERRUPTED_BY_POLICY_CHANGE))) {
            // A replacement request starts its own deadline. A late cancel
            // from the old address must not disarm the new request.
            if (!g_strcmp0(uri, webkit_web_view_get_uri(view))) st->initial.cancel();
            return TRUE;
        }
        g_printerr("streamhub-wpe: load failure stage=%d domain=%s code=%d\n",
                   stage, g_quark_to_string(error->domain), error->code);
        if (st->diagnostic) {
            st->loadFailed = true;
            st->failed = true;
            g_main_loop_quit(st->loop);
            return TRUE;
        }
        if (st->initial.failed()) st->showRetry(uri);
        return TRUE;
    }), &state);
    g_signal_connect(webView, "close", G_CALLBACK(+[](WebKitWebView *, gpointer data) {
        g_main_loop_quit(static_cast<AppState *>(data)->loop);
    }), &state);
    g_signal_connect(webView, "web-process-terminated", G_CALLBACK(+[](WebKitWebView *,
            WebKitWebProcessTerminationReason reason, gpointer data) {
        g_printerr("streamhub-wpe: web process exited reason=%d\n", reason);
        auto *state = static_cast<AppState *>(data);
        state->failed = true;
        g_main_loop_quit(state->loop);
    }), &state);
    g_signal_connect(webView, "create", G_CALLBACK(onCreateWebView), &state);
    g_signal_connect(webView, "enter-fullscreen", G_CALLBACK(onEnterFullscreen), &state);
    g_signal_connect(webView, "leave-fullscreen", G_CALLBACK(onLeaveFullscreen), &state);

    WPEToplevel *created = nullptr;
    WPEView *wpeView = webkit_web_view_get_wpe_view(webView);
    if (!wpeView) {
        g_printerr("streamhub-wpe: no platform view\n");
        return 1;
    } else {
        g_signal_connect(wpeView, "closed", G_CALLBACK(onViewClosed), &state);
        g_signal_connect(wpeView, "event", G_CALLBACK(onViewEvent), &state);
        WPEToplevel *toplevel = wpe_view_get_toplevel(wpeView);
        if (!toplevel) {
            created = wpe_display_create_toplevel(display, 1);
            if (created) wpe_view_set_toplevel(wpeView, created);
            toplevel = wpe_view_get_toplevel(wpeView);
        }
        if (!toplevel) {
            // An invisible owner would otherwise hold the shared provider
            // profile indefinitely and make every subsequent launch fail.
            g_printerr("streamhub-wpe: no platform window\n");
            return 1;
        }
        wpe_toplevel_set_title(toplevel, title.c_str());
        WPEScreen *screen = wpe_toplevel_get_screen(toplevel);
        if (!screen && wpe_display_get_n_screens(display)) screen = wpe_display_get_screen(display, 0);
        const int width = screen ? wpe_screen_get_width(screen) : 0;
        const int height = screen ? wpe_screen_get_height(screen) : 0;
        if (provider && web::touch(form))
            webkit_web_view_set_zoom_level(webView, web::touchZoom(form, width, height));
        if (!fullscreen || !wpe_toplevel_fullscreen(toplevel)) {
            const auto size = web::windowSize(form, width, height);
            wpe_toplevel_resize(toplevel, size.width, size.height);
        }
        // The platform maps the view when it can be shown.
        wpe_view_set_visible(wpeView, TRUE);
    }

    const guint terminate = g_unix_signal_add(SIGTERM, +[](gpointer data) -> gboolean {
        g_main_loop_quit(static_cast<AppState *>(data)->loop);
        return G_SOURCE_CONTINUE;
    }, &state);
    // Also bound diagnostics when JavaScript never runs or the web process
    // stops responding before its own playback timeout can fire.
    const guint watchdog = !state.diagnostic ? 0 : g_timeout_add_seconds(25, +[](gpointer data) -> gboolean {
        auto *st = static_cast<AppState *>(data);
        g_printerr("WPE %s timed out\n", st->expected ? "landing page" : "media check");
        st->failed = true;
        g_main_loop_quit(st->loop);
        return G_SOURCE_CONTINUE;
    }, &state);

    if (siteCheck) {
        // No cookies from the user's profile, no URLs or titles in the report.
        // A consent page is a successful navigation but not the service.
        webkit_web_view_set_is_muted(webView, TRUE);
        g_signal_connect(webView, "load-changed", G_CALLBACK(+[](WebKitWebView *view,
                WebKitLoadEvent event, gpointer data) {
            if (event != WEBKIT_LOAD_FINISHED) return;
            auto *st = static_cast<AppState *>(data);
            if (st->loadFailed) return;
            auto *resource = webkit_web_view_get_main_resource(view);
            auto *response = resource ? webkit_web_resource_get_response(resource) : nullptr;
            unsigned status = response ? webkit_uri_response_get_status_code(response) : 0;
            const char *uri = webkit_web_view_get_uri(view);
            const char *name = webkit_web_view_get_title(view);
            const char *kind = web::page(st->expected, uri);
            st->failed = status < 200 || status >= 300 || !name || !*name || std::strcmp(kind, "service");
            g_print("WPE HTTP %u page=%s title=%s\n", status, kind, name && *name ? "yes" : "no");
            g_main_loop_quit(st->loop);
        }), &state);
        webkit_web_view_load_uri(webView, url.c_str());
    } else if (mediaCheck) {
        g_signal_connect(webView, "notify::title", G_CALLBACK(+[](WebKitWebView *view, GParamSpec *, gpointer data) {
            const char *result = webkit_web_view_get_title(view);
            if (!result || !(g_str_has_prefix(result, "PASS ") || g_str_has_prefix(result, "FAIL "))) return;
            auto *st = static_cast<AppState *>(data);
            st->failed = !g_str_has_prefix(result, "PASS ");
            g_print("WPE %s\n", result);
            g_main_loop_quit(st->loop);
        }), &state);
        webkit_web_view_load_html(webView, probe.c_str(), nullptr);
    } else {
        g_signal_connect(webView, "decide-policy", G_CALLBACK(+[](WebKitWebView *, WebKitPolicyDecision *decision,
                WebKitPolicyDecisionType type, gpointer data) -> gboolean {
            auto *st = static_cast<AppState *>(data);
            if (type != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) return FALSE;
            auto *action = webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(decision));
            auto *request = webkit_navigation_action_get_request(action);
            if (g_strcmp0(webkit_uri_request_get_uri(request), "about:blank#streamhub-retry")) return FALSE;
            webkit_policy_decision_ignore(decision);
            st->retry(); // pointer or touchscreen activation
            return TRUE;
        }), &state);
        g_signal_connect(webView, "load-changed", G_CALLBACK(+[](WebKitWebView *,
                WebKitLoadEvent event, gpointer data) {
            auto *st = static_cast<AppState *>(data);
            if (event == WEBKIT_LOAD_STARTED) st->initial.started();
            if (event == WEBKIT_LOAD_COMMITTED) {
                if (!st->alternate) st->retryUrl.clear();
                st->alternate = false;
                st->initial.committed();
            }
        }), &state);
        state.initial.begin([&] {
            // Fall back to the launch address only on the initial deadline.
            state.showRetry(url.c_str(), true);
        });
        webkit_web_view_load_uri(webView, url.c_str());
    }
    {
        owner.onStop = [&] { released = true; g_main_loop_quit(state.loop); };
#ifdef STREAMHUB_WPE_ACTIVATION
        web::WaylandActivation activation(wpeView, appId);
#endif
        owner.onActivate = [&](const std::string &token) {
#ifdef STREAMHUB_WPE_ACTIVATION
            if (token.empty() && presentWindow(appId)) return;
            activation.activate(token);
#else
            (void)token;
            wpe_view_set_visible(wpeView, TRUE);
            presentWindow(appId);
#endif
        };
        if (activateOnMap) owner.onActivate(startupToken);
        startupToken.clear();
        // A Hub-owned window can be selected again after switching away.
        // Use its existing parent pipe, with no second browser or page load.
        struct Parent { web::ProfileOwner &owner; guint watch = 0; } parent{owner};
        if (stdinActivate) {
            parent.watch = g_unix_fd_add(STDIN_FILENO, G_IO_IN, +[](int fd, GIOCondition, gpointer data) -> gboolean {
                auto &p = *static_cast<Parent *>(data);
                char request;
                const auto n = read(fd, &request, 1);
                if (n < 0 && errno == EINTR) return G_SOURCE_CONTINUE;
                if (n != 1 || request != 'A') {
                    p.watch = 0;
                    return G_SOURCE_REMOVE;
                }
                p.owner.onActivate({});
                return G_SOURCE_CONTINUE;
            }, &parent);
        }
#ifdef STREAMHUB_WPE_IDLE
        // Release the inhibitor and disconnect callbacks before destroying the view.
        WpeWaylandIdle idle;
        if (j42d && fullscreen && !mediaCheck && !siteCheck)
            idle.watch(webView, wpeView);
#endif
        if (!released) g_main_loop_run(state.loop);
        if (parent.watch) g_source_remove(parent.watch);
        owner.onActivate = {};
        owner.onStop = {};
    }

    controls.stop();
    state.initial.cancel();
    if (watchdog) g_source_remove(watchdog);
    if (terminate) g_source_remove(terminate);
    g_signal_handlers_disconnect_by_data(wpeView, &state);
    g_signal_handlers_disconnect_by_data(webView, &state);
    g_object_unref(webView);
    if (created) g_object_unref(created);
    g_main_loop_unref(state.loop);
    g_object_unref(settings);
    g_object_unref(ucm);
    g_object_unref(session);
    return state.failed ? 1 : 0;
}
