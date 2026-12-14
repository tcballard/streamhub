#pragma once
#include <wpe/webkit.h>
#include <wpe/wayland/wpe-wayland.h>
#include "streamhub-idle.h"

// The TV's labwc session has no Inhibit portal. Use the window's native
// Wayland surface only while WebKit reports audible foreground playback.
class WpeWaylandIdle {
    WebKitWebView *web = nullptr;
    WPEView *view = nullptr;
    wl_registry *registry = nullptr;
    zwp_idle_inhibit_manager_v1 *manager = nullptr;
    zwp_idle_inhibitor_v1 *inhibitor = nullptr;
    wl_surface *surface = nullptr;
    uint32_t globalId = 0;

    void clear() {
        if (inhibitor) zwp_idle_inhibitor_v1_destroy(inhibitor);
        inhibitor = nullptr;
        surface = nullptr;
    }
    void update() {
        auto *top = wpe_view_get_toplevel(view);
        if (!manager || !top || !WPE_IS_TOPLEVEL_WAYLAND(top)
            || !wpe_view_get_visible(view) || !wpe_view_get_mapped(view)
            || !wpe_view_get_has_focus(view) || !webkit_web_view_is_playing_audio(web)
            || webkit_web_view_get_is_muted(web) || !webkit_web_view_get_is_web_process_responsive(web)) {
            clear();
            return;
        }
        auto *current = wpe_toplevel_wayland_get_wl_surface(WPE_TOPLEVEL_WAYLAND(top));
        if (surface == current) return;
        clear();
        if (current) {
            inhibitor = zwp_idle_inhibit_manager_v1_create_inhibitor(manager, current);
            if (inhibitor) surface = current;
        }
    }
    static void changed(GObject *, GParamSpec *, gpointer data) {
        static_cast<WpeWaylandIdle *>(data)->update();
    }
    static void global(void *data, wl_registry *reg, uint32_t id, const char *name, uint32_t) {
        auto *self = static_cast<WpeWaylandIdle *>(data);
        if (self->manager || g_strcmp0(name, zwp_idle_inhibit_manager_v1_interface.name)) return;
        self->manager = static_cast<zwp_idle_inhibit_manager_v1 *>(
            wl_registry_bind(reg, id, &zwp_idle_inhibit_manager_v1_interface, 1));
        self->globalId = id;
        self->update();
    }
    static void removed(void *data, wl_registry *, uint32_t id) {
        auto *self = static_cast<WpeWaylandIdle *>(data);
        if (self->manager && id == self->globalId) {
            self->clear();
            zwp_idle_inhibit_manager_v1_destroy(self->manager);
            self->manager = nullptr;
        }
    }
public:
    void watch(WebKitWebView *webView, WPEView *platformView) {
        auto *display = wpe_view_get_display(platformView);
        if (!WPE_IS_DISPLAY_WAYLAND(display)) return;
        auto *native = wpe_display_wayland_get_wl_display(WPE_DISPLAY_WAYLAND(display));
        if (!native || !(registry = wl_display_get_registry(native))) return;
        web = webView;
        view = platformView;
        for (auto signal : {"notify::is-playing-audio", "notify::is-muted", "notify::is-web-process-responsive"})
            g_signal_connect(web, signal, G_CALLBACK(changed), this);
        for (auto signal : {"notify::visible", "notify::mapped", "notify::has-focus", "notify::toplevel"})
            g_signal_connect(view, signal, G_CALLBACK(changed), this);
        static const wl_registry_listener listener{global, removed};
        wl_registry_add_listener(registry, &listener, this);
    }
    ~WpeWaylandIdle() {
        if (!registry) return;
        g_signal_handlers_disconnect_by_data(view, this);
        g_signal_handlers_disconnect_by_data(web, this);
        clear();
        if (manager) zwp_idle_inhibit_manager_v1_destroy(manager);
        wl_registry_destroy(registry);
    }
};
