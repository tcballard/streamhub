#pragma once

#include <gio/gio.h>
#include <wpe/webkit.h>
#include <string>

namespace web {

// A TV remote needs to know when its buttons are useful, never the page URL,
// title, video source, cookies or contents of an input. No remote methods.
// The receiver still sends regular keys to the foreground Wayland window.
class BrowserControls {
    static constexpr auto name = "org.omarchy.StreamHub.Web";
    static constexpr auto path = "/org/omarchy/StreamHub/Web";
    static constexpr auto world = "org.omarchy.StreamHub.Controls";
    static constexpr auto api = R"XML(<node>
      <interface name="org.omarchy.StreamHub.Web">
        <property name="AppId" type="s" access="read"/>
        <property name="BrowserControls" type="u" access="read"/>
        <property name="SearchSession" type="u" access="read"/>
      </interface>
    </node>)XML";

    // Use a private script world in the top frame. Keep the same eligibility
    // rules as kTvMediaKeys. No polling or per-frame page scans.
    static constexpr auto script = R"JS(
(() => {
  let last = -1;
  const send = value => {
    if (value === last) return;
    last = value;
    window.webkit.messageHandlers.streamhubControls.postMessage(value);
  };
  // Report only a change in search focus. Never read field values or
  // transmit labels, page URLs or keystrokes to the paired controller.
  let field = null;
  const edits = new MutationObserver(changes => {
    if (field && (!field.isConnected || changes.some(c => c.type === 'attributes'))) search();
  });
  // Some providers use a normal text box with a search label, including
  // iPlayer. Keep any unrecognized fields on the manual, masked path.
  const isSearch = input => input.type === 'search' || (input.type === 'text' && (
    input.matches('[role="searchbox"],[inputmode="search"],[enterkeyhint="search"],' +
                  '[name="q"],[name="query"],[name="search"],[placeholder^="Search" i],[aria-label^="Search" i]') ||
    input.closest('search,[role="search"]')));
  function search(clear = false) {
    const input = document.activeElement;
    const next = !clear && document.hasFocus() && !document.hidden &&
      input instanceof HTMLInputElement && !input.disabled && !input.readOnly &&
      isSearch(input) &&
      !/password|one-time-code|cc-/i.test(input.autocomplete) && input.getClientRects().length ? input : null;
    if (next === field) return;
    edits.disconnect();
    field = next;
    if (field) {
      edits.observe(field, {attributes:true, attributeFilter:['type','disabled','readonly','hidden',
        'autocomplete','inputmode','enterkeyhint','role','aria-label','placeholder','name']});
      for (let parent = field.parentNode; parent; parent = parent.parentNode)
        edits.observe(parent, {childList:true});
    }
    window.webkit.messageHandlers.streamhubControls.postMessage(!!field);
  }
  document.addEventListener('focusin', event => {
    if (event.target instanceof HTMLInputElement) requestAnimationFrame(() => search());
  }, true);
  document.addEventListener('focusout', () => search(true), true);
  document.addEventListener('visibilitychange', () => search());
  window.addEventListener('focus', () => search());
  window.addEventListener('blur', () => search(true));
  window.addEventListener('pageshow', () => search());
  window.addEventListener('pagehide', () => search(true));

  let watched = [];
  let announced = null;
  // Moving a paused video between views can leave it detached for a
  // while. It emits no new play/pause event when rendered again. Listen
  // only to those elements until one returns or another player takes over.
  const returning = new ResizeObserver(entries => {
    if (entries.some(entry => document.contains(entry.target))) {
      returning.disconnect();
      update();
    }
  });
  const removed = new MutationObserver(changes => {
    if (changes.some(c => Array.from(c.removedNodes).some(n => watched.some(v => n.contains(v))))) update();
  });
  function update() {
    removed.disconnect();
    const ready = Array.from(document.querySelectorAll('video,audio')).filter(v =>
      !v.error && !v.ended && (!v.paused || v.played.length));
    if (ready.length || watched.length) returning.disconnect();
    if (!ready.length) {
      for (const v of watched) if (!v.isConnected) returning.observe(v);
    }
    watched = ready;
    if (announced && (!watched.includes(announced) || announced.paused)) announced = null;
    const active = ready.filter(v => !v.paused);
    const players = active.length ? active : ready;
    for (const v of ready) {
      for (let node = v.parentNode; node; node = node.parentNode)
        removed.observe(node, {childList:true});
    }
    send(players.length === 1 ? (players[0].paused ? 33 : 1) : 0);
  }
  for (const event of ['play','playing','pause','ended','emptied','error']) {
    document.addEventListener(event, e => {
      if (e.target instanceof HTMLMediaElement) update();
    }, true);
  }
  // Foreground audio takes over from the native StreamHub player. Ignore
  // muted previews, background tabs and repeated events while buffering.
  const claimAudio = e => {
    const v = e.target;
    if (!e.isTrusted || !(v instanceof HTMLMediaElement)) return;
    if (v.paused || v.ended || v.muted || v.volume === 0) {
      if (v === announced) announced = null;
      return;
    }
    if (announced === v || v.readyState < 2 || document.hidden || !document.hasFocus()) return;
    // Unmuted video-only previews have the same volume defaults as a
    // movie. Only an enabled soundtrack may interrupt another app.
    if (!v.audioTracks || !Array.from(v.audioTracks).some(track => track.enabled)) return;
    if (watched.filter(p => !p.paused).length !== 1 || !watched.includes(v)) return;
    announced = v;
    window.webkit.messageHandlers.streamhubControls.postMessage(2);
  };
  document.addEventListener('playing', claimAudio, true);
  document.addEventListener('volumechange', claimAudio, true);
  window.addEventListener('pageshow', update);
  window.addEventListener('pagehide', () => {
    removed.disconnect();
    returning.disconnect();
    watched = [];
    announced = null;
    send(0);
  });
})();
)JS";

    // Don't take focus, start an app, or guess between several players.
    // The opposite direction uses StreamHub's own playback status change.
    static constexpr auto playerService = "org.mpris.MediaPlayer2.streamhub";
    static constexpr auto playerPath = "/org/mpris/MediaPlayer2";
    static constexpr auto playerApi = "org.mpris.MediaPlayer2.Player";
    static constexpr auto pauseBackground = R"JS(
(() => {
  if (document.hasFocus() && !document.hidden) return;
  const playing = Array.from(document.querySelectorAll('video,audio')).filter(v =>
    !v.error && !v.ended && !v.paused && !v.muted && v.volume > 0 &&
    v.audioTracks && Array.from(v.audioTracks).some(track => track.enabled));
  if (playing.length === 1) playing[0].pause();
})();
)JS";

    WebKitWebView *view = nullptr;
    const bool *fullscreen = nullptr;
    std::string appId;
    guint media = 0;
    guint searchSession = 0;
    guint owner = 0;
    GDBusConnection *bus = nullptr;
    guint registration = 0;
    guint statusSubscription = 0;
    bool watching = false;

    static GVariant *read(GDBusConnection *, const gchar *, const gchar *, const gchar *,
                          const gchar *property, GError **, gpointer data) {
        const auto *self = static_cast<BrowserControls *>(data);
        if (g_str_equal(property, "AppId")) return g_variant_new_string(self->appId.c_str());
        if (g_str_equal(property, "SearchSession")) return g_variant_new_uint32(self->searchSession);
        if (!g_str_equal(property, "BrowserControls")) return nullptr;
        guint flags = self->media;
        if (*self->fullscreen || webkit_web_view_can_go_back(self->view)) flags |= 2;
        if (webkit_web_view_can_go_forward(self->view)) flags |= 4;
        return g_variant_new_uint32(flags);
    }

    static void nativeChanged(GDBusConnection *, const gchar *, const gchar *, const gchar *,
                              const gchar *, GVariant *params, gpointer data) {
        auto *self = static_cast<BrowserControls *>(data);
        if (!self->view || self->media != 1 || !g_variant_is_of_type(params, G_VARIANT_TYPE("(sa{sv}as)"))) return;
        g_autoptr(GVariant) changed = g_variant_get_child_value(params, 1);
        const gchar *status = nullptr;
        if (g_variant_lookup(changed, "PlaybackStatus", "&s", &status) && g_str_equal(status, "Playing"))
            webkit_web_view_evaluate_javascript(self->view, pauseBackground, -1, world,
                                                nullptr, nullptr, nullptr, nullptr);
    }

    void detach() {
        if (statusSubscription) g_dbus_connection_signal_unsubscribe(bus, statusSubscription);
        statusSubscription = 0;
        if (registration) g_dbus_connection_unregister_object(bus, registration);
        registration = 0;
        g_clear_object(&bus);
    }

    static void connected(GDBusConnection *connection, const gchar *, gpointer data) {
        auto *self = static_cast<BrowserControls *>(data);
        self->detach();
        g_autoptr(GDBusNodeInfo) schema = g_dbus_node_info_new_for_xml(api, nullptr);
        if (!schema) return;
        static const GDBusInterfaceVTable handlers = {nullptr, read, nullptr, {}};
        self->bus = G_DBUS_CONNECTION(g_object_ref(connection));
        self->registration = g_dbus_connection_register_object(connection, path, schema->interfaces[0],
                                                                &handlers, self, nullptr, nullptr);
        self->statusSubscription = g_dbus_connection_signal_subscribe(connection, playerService,
            "org.freedesktop.DBus.Properties", "PropertiesChanged", playerPath, playerApi,
            G_DBUS_SIGNAL_FLAGS_NONE, nativeChanged, self, nullptr);
    }

public:
    BrowserControls() = default;
    BrowserControls(const BrowserControls &) = delete;
    BrowserControls &operator=(const BrowserControls &) = delete;
    ~BrowserControls() { stop(); }

    void watch(WebKitWebView *webView, const std::string &id, const bool &htmlFullscreen) {
        if (!g_getenv("DBUS_SESSION_BUS_ADDRESS")) return;
        view = webView;
        fullscreen = &htmlFullscreen;
        appId = id;
        auto *manager = webkit_web_view_get_user_content_manager(view);
        g_signal_connect(manager, "script-message-received::streamhubControls",
            G_CALLBACK(+[](WebKitUserContentManager *, JSCValue *value, gpointer data) {
                auto *self = static_cast<BrowserControls *>(data);
                if (value && jsc_value_is_boolean(value)) {
                    // A fresh generation prevents a delayed edit being sent to
                    // the next search field or a replacement provider window.
                    self->searchSession = jsc_value_to_boolean(value) ? (g_random_int() | 1U) : 0;
                    return;
                }
                const int bits = value && jsc_value_is_number(value) ? jsc_value_to_int32(value) : 0;
                if (bits == 2) {
                    if (self->media == 1 && self->bus)
                        g_dbus_connection_call(self->bus, playerService, playerPath, playerApi, "Pause",
                            nullptr, nullptr, G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, nullptr, nullptr, nullptr);
                    return;
                }
                self->media = (bits == 1 || bits == 33) ? bits : 0;
            }), this);
        watching = webkit_user_content_manager_register_script_message_handler(manager, "streamhubControls", world);
        if (watching) {
            auto *observer = webkit_user_script_new_for_world(script, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, world, nullptr, nullptr);
            webkit_user_content_manager_add_script(manager, observer);
            webkit_user_script_unref(observer);
        }
        g_signal_connect(view, "load-changed", G_CALLBACK(+[](WebKitWebView *, WebKitLoadEvent event, gpointer data) {
            auto *self = static_cast<BrowserControls *>(data);
            if (event == WEBKIT_LOAD_STARTED || event == WEBKIT_LOAD_COMMITTED) self->searchSession = 0;
            if (event == WEBKIT_LOAD_COMMITTED) self->media = 0;
        }), this);
        owner = g_bus_own_name(G_BUS_TYPE_SESSION, name, G_BUS_NAME_OWNER_FLAGS_NONE, connected,
                               nullptr, nullptr, this, nullptr);
    }

    void stop() {
        if (!view) return;
        if (owner) g_bus_unown_name(owner);
        owner = 0;
        detach();
        auto *manager = webkit_web_view_get_user_content_manager(view);
        g_signal_handlers_disconnect_by_data(manager, this);
        g_signal_handlers_disconnect_by_data(view, this);
        if (watching) webkit_user_content_manager_unregister_script_message_handler(manager, "streamhubControls", world);
        view = nullptr;
    }
};

} // namespace web
