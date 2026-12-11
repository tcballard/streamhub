// streamhub-wpe — Lightweight native Wayland WPE WebKit kiosk runtime for StreamHub.
// Uses ~180–220 MB RAM (vs ~1 GB for Chromium/QtWebEngine), making DRM & web streaming
// services viable and borderless on 2 GB aarch64 devices like Apple TV HD (j42d).

#include <glib.h>
#include <wpe/webkit.h>
#include <wpe/wpe-platform.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

constexpr const char *kInitScript = R"JS(
(() => {
  const injectStyle = () => {
    if (document.getElementById('streamhub-css')) return;
    let css = '::-webkit-scrollbar{display:none!important;width:0!important;height:0!important;}'
            + '*{scrollbar-width:none!important;}';
    const h = location.hostname;
    if (h.endsWith('bbc.co.uk') && location.pathname.startsWith('/iplayer')) {
      css += '#orbit-header,#orb-banner,#orb-footer,.orbit-footer,[data-bbc-container="nav"],.orb-nav-section{display:none!important;}';
    } else if (h.includes('primevideo.com') || h.includes('amazon.')) {
      css += '#navFooter,.dv-footer,footer,[data-testid="upsell-banner"],#pv-nav-upsell{display:none!important;}';
    } else if (h.endsWith('netflix.com')) {
      css += '.member-footer,.site-footer-wrapper{display:none!important;}';
    } else if (h.endsWith('disneyplus.com')) {
      css += 'footer,#footer,.app-banner{display:none!important;}';
    } else if (h.endsWith('max.com')) {
      css += 'footer{display:none!important;}';
    } else if (h.endsWith('tv.apple.com')) {
      css += '#ac-globalnav,#ac-globalfooter,footer{display:none!important;}';
    } else if (h.endsWith('itv.com')) {
      css += 'footer,[data-testid="footer"]{display:none!important;}';
    }
    const s = document.createElement('style');
    s.id = 'streamhub-css';
    s.textContent = css;
    (document.head || document.documentElement).appendChild(s);
  };
  injectStyle();
  document.addEventListener('DOMContentLoaded', injectStyle, { once: true });

  if (!window.__streamhubAutoFs) {
    window.__streamhubAutoFs = true;
    document.addEventListener('play', (e) => {
      const v = e.target;
      if (!v || v.tagName !== 'VIDEO' || document.fullscreenElement) return;
      if (v.muted || (v.videoWidth && v.videoWidth < 320)) return;
      const target = v.closest('#smp-wrapper, .p_playerContainer, .webPlayerUIContainer, .dv-player-fullscreen, .watch-video, .btm-media-player, [data-testid="player-container"]') || v;
      if (target && target.requestFullscreen) target.requestFullscreen().catch(() => {});
    }, true);
  }
})();
)JS";

struct AppState {
    GMainLoop *loop = nullptr;
    WebKitWebView *webView = nullptr;
    bool htmlFullscreen = false;
};

void onToplevelClosed(WPEToplevel * /*toplevel*/, gpointer userData) {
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

gboolean onViewEvent(WPEView * /*view*/, WPEEvent *event, gpointer userData) {
    auto *st = static_cast<AppState *>(userData);
    if (!st || !event)
        return FALSE;

    if (wpe_event_get_event_type(event) == WPE_EVENT_KEYBOARD_KEY_DOWN) {
        const guint keyval = wpe_event_keyboard_get_keyval(event);
        const WPEModifiers mods = wpe_event_get_modifiers(event);
        const bool ctrl = (mods & WPE_MODIFIER_KEYBOARD_CONTROL) != 0;
        const bool alt = (mods & WPE_MODIFIER_KEYBOARD_ALT) != 0;

        // Ctrl+Q or Alt+F4 always exits immediately back to StreamHub.
        if ((ctrl && (keyval == WPE_KEY_q || keyval == WPE_KEY_Q))
            || (alt && keyval == WPE_KEY_F4)) {
            g_main_loop_quit(st->loop);
            return TRUE;
        }
        // Escape / Siri Remote Menu: if not inside HTML5 video fullscreen,
        // navigate back if history exists or exit straight back to StreamHub.
        if (keyval == WPE_KEY_Escape && !st->htmlFullscreen) {
            if (st->webView && webkit_web_view_can_go_back(st->webView)) {
                webkit_web_view_go_back(st->webView);
            } else {
                g_main_loop_quit(st->loop);
            }
            return TRUE;
        }
        // Backspace / Alt+Left navigates back.
        if (alt && keyval == WPE_KEY_Left && st->webView && webkit_web_view_can_go_back(st->webView)) {
            webkit_web_view_go_back(st->webView);
            return TRUE;
        }
    }
    return FALSE;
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
                 "Usage: %s [--fullscreen] [--title NAME] <url>\n"
                 "Lightweight native Wayland WPE WebKit runtime for StreamHub.\n",
                 argv0);
}

} // namespace

int main(int argc, char **argv) {
    bool fullscreen = false;
    std::string title = "StreamHub";
    std::string url;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--fullscreen") == 0 || std::strcmp(argv[i], "-f") == 0) {
            fullscreen = true;
        } else if ((std::strcmp(argv[i], "--title") == 0 || std::strcmp(argv[i], "-t") == 0) && i + 1 < argc) {
            title = argv[++i];
        } else if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            printUsage(argv[0]);
            return 0;
        } else if (argv[i][0] != '-') {
            url = argv[i];
        }
    }

    if (url.empty()) {
        printUsage(argv[0]);
        return 1;
    }

    GError *err = nullptr;
    WPEDisplay *display = wpe_display_get_default();
    if (!display || !wpe_display_connect(display, &err)) {
        std::fprintf(stderr, "streamhub-wpe: failed to connect WPE display: %s\n",
                     err ? err->message : "no display available");
        g_clear_error(&err);
        return 1;
    }

    const char *dataBase = g_get_user_data_dir();
    const char *cacheBase = g_get_user_cache_dir();
    gchar *dataDir = g_build_filename(dataBase, "streamhub", "wpe", "data", nullptr);
    gchar *cacheDir = g_build_filename(cacheBase, "streamhub", "wpe", "cache", nullptr);
    g_mkdir_with_parents(dataDir, 0700);
    g_mkdir_with_parents(cacheDir, 0700);

    WebKitNetworkSession *session = webkit_network_session_new(dataDir, cacheDir);
    WebKitCookieManager *cookies = webkit_network_session_get_cookie_manager(session);
    gchar *cookieFile = g_build_filename(dataDir, "cookies.sqlite", nullptr);
    webkit_cookie_manager_set_persistent_storage(cookies, cookieFile, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    webkit_cookie_manager_set_accept_policy(cookies, WEBKIT_COOKIE_POLICY_ACCEPT_ALWAYS);
    g_free(cookieFile);
    g_free(dataDir);
    g_free(cacheDir);

    WebKitUserContentManager *ucm = webkit_user_content_manager_new();
    WebKitUserScript *script = webkit_user_script_new(
        kInitScript,
        WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
        nullptr,
        nullptr);
    webkit_user_content_manager_add_script(ucm, script);
    webkit_user_script_unref(script);

    WebKitSettings *settings = webkit_settings_new();
    webkit_settings_set_enable_encrypted_media(settings, TRUE);
    webkit_settings_set_enable_mediasource(settings, TRUE);
    webkit_settings_set_enable_media_stream(settings, TRUE);
    webkit_settings_set_media_playback_requires_user_gesture(settings, FALSE);
    webkit_settings_set_enable_smooth_scrolling(settings, TRUE);
    webkit_settings_set_enable_javascript(settings, TRUE);
    webkit_settings_set_javascript_can_open_windows_automatically(settings, TRUE);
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

    g_signal_connect(webView, "create", G_CALLBACK(onCreateWebView), &state);
    g_signal_connect(webView, "enter-fullscreen", G_CALLBACK(onEnterFullscreen), &state);
    g_signal_connect(webView, "leave-fullscreen", G_CALLBACK(onLeaveFullscreen), &state);

    WPEView *wpeView = webkit_web_view_get_wpe_view(webView);
    if (wpeView) {
        g_signal_connect(wpeView, "event", G_CALLBACK(onViewEvent), &state);
        WPEToplevel *toplevel = wpe_view_get_toplevel(wpeView);
        if (toplevel) {
            wpe_toplevel_set_title(toplevel, title.c_str());
            g_signal_connect(toplevel, "closed", G_CALLBACK(onToplevelClosed), &state);
            if (fullscreen) {
                wpe_toplevel_fullscreen(toplevel);
            } else {
                wpe_toplevel_resize(toplevel, 1280, 720);
            }
        }
        wpe_view_map(wpeView);
    }

    webkit_web_view_load_uri(webView, url.c_str());
    g_main_loop_run(state.loop);

    g_main_loop_unref(state.loop);
    g_object_unref(webView);
    g_object_unref(settings);
    g_object_unref(ucm);
    g_object_unref(session);
    g_object_unref(display);
    return 0;
}
