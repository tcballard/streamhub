#pragma once

#include <string>
#include <wpe/wayland/wpe-wayland.h>
#include "streamhub-activation.h"

namespace web {

// WPE's view focus flag is informational. Only the compositor can raise
// the existing surface. Consume a launcher's token once, or request one
// from the compositor when launched without startup notification.
class WaylandActivation {
    WPEView *view = nullptr;
    wl_registry *registry = nullptr;
    xdg_activation_v1 *manager = nullptr;
    xdg_activation_token_v1 *request = nullptr;
    uint32_t globalId = 0;
    std::string appId;
    std::string token;
    bool pending = false;

    void submit() {
        if (!pending || !manager || !wpe_view_get_mapped(view)) return;
        auto *top = wpe_view_get_toplevel(view);
        if (!top || !WPE_IS_TOPLEVEL_WAYLAND(top)) return;
        auto *surface = wpe_toplevel_wayland_get_wl_surface(WPE_TOPLEVEL_WAYLAND(top));
        if (!surface) return;
        if (!token.empty()) {
            xdg_activation_v1_activate(manager, token.c_str(), surface);
            pending = false;
            token.clear();
        } else if (!request) {
            request = xdg_activation_v1_get_activation_token(manager);
            static const xdg_activation_token_v1_listener listener{
                [](void *data, xdg_activation_token_v1 *req, const char *value) {
                    auto &self = *static_cast<WaylandActivation *>(data);
                    if (self.pending && value && *value) self.token = value;
                    xdg_activation_token_v1_destroy(req);
                    self.request = nullptr;
                    if (!self.token.empty()) self.submit();
                }
            };
            xdg_activation_token_v1_add_listener(request, &listener, this);
            xdg_activation_token_v1_set_app_id(request, appId.c_str());
            xdg_activation_token_v1_commit(request);
        }
    }

    void clear() {
        if (request) xdg_activation_token_v1_destroy(request);
        if (manager) xdg_activation_v1_destroy(manager);
        manager = nullptr;
        request = nullptr;
    }

public:
    WaylandActivation(WPEView *platformView, const std::string &id) : view(platformView), appId(id) {
        auto *display = wpe_view_get_display(view);
        if (!WPE_IS_DISPLAY_WAYLAND(display)) return;
        auto *native = wpe_display_wayland_get_wl_display(WPE_DISPLAY_WAYLAND(display));
        if (!native || !(registry = wl_display_get_registry(native))) return;
        static const wl_registry_listener listener{
            [](void *data, wl_registry *reg, uint32_t id, const char *name, uint32_t) {
                auto &self = *static_cast<WaylandActivation *>(data);
                if (self.manager || g_strcmp0(name, xdg_activation_v1_interface.name)) return;
                self.manager = static_cast<xdg_activation_v1 *>(
                    wl_registry_bind(reg, id, &xdg_activation_v1_interface, 1));
                self.globalId = id;
                self.submit();
            },
            [](void *data, wl_registry *, uint32_t id) {
                auto &self = *static_cast<WaylandActivation *>(data);
                if (self.manager && self.globalId == id) self.clear();
            }
        };
        wl_registry_add_listener(registry, &listener, this);
        g_signal_connect(view, "notify::mapped", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer data) {
            static_cast<WaylandActivation *>(data)->submit();
        }), this);
    }
    ~WaylandActivation() {
        if (!registry) return;
        g_signal_handlers_disconnect_by_data(view, this);
        clear();
        wl_registry_destroy(registry);
    }

    void activate(const std::string &value) {
        token = value;
        pending = true;
        wpe_view_set_visible(view, TRUE);
        submit();
    }
};

} // namespace web
