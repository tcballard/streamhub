#pragma once

#include <wpe/webkit.h>

namespace web {

// Rebuilding iPlayer results destroys the previously focused DOM node.
// Keep only a number on its WebKit history item, never a URL, input or
// element index. Removing the item also discards its focus state.
inline void watchHistoryFocus(WebKitWebView *view) {
    auto *manager = webkit_web_view_get_user_content_manager(view);
    constexpr auto world = "org.omarchy.StreamHub.Focus";
    if (!webkit_user_content_manager_register_script_message_handler_with_reply(
            manager, "streamhubReturn", world)) return;
    g_signal_connect_object(manager, "script-message-with-reply-received::streamhubReturn",
        G_CALLBACK(+[](WebKitUserContentManager *, JSCValue *value,
                       WebKitScriptMessageReply *reply, gpointer data) -> gboolean {
            auto *list = webkit_web_view_get_back_forward_list(WEBKIT_WEB_VIEW(data));
            auto *item = webkit_back_forward_list_get_current_item(list);
            const int token = jsc_value_is_number(value) ? jsc_value_to_int32(value) : -1;
            constexpr auto key = "streamhub-programme";
            if (item && token > 0) g_object_set_data(G_OBJECT(item), key, GINT_TO_POINTER(token));
            const int saved = item && token == 0 ? GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), key)) : 0;
            g_autoptr(JSCValue) result = jsc_value_new_number(jsc_value_get_context(value), saved);
            webkit_script_message_reply_return_value(reply, result);
            return TRUE;
        }), G_OBJECT(view), G_CONNECT_DEFAULT);

    constexpr auto script = R"JS(
(() => {
  if (!/^\/iplayer(?:\/|$)/.test(location.pathname)) return;
  const bridge = window.webkit.messageHandlers.streamhubReturn;
  const token = a => {
    if (!a || a.origin !== location.origin || !/^\/iplayer\/episodes?\//.test(a.pathname)) return 0;
    let hash = 2166136261;
    for (const c of a.pathname) hash = Math.imul(hash ^ c.charCodeAt(0), 16777619);
    return (hash & 0x7fffffff) || 1;
  };

  // Spatial navigation and scrollIntoView expose the link's box. The
  // programme's focus ring extends beyond it and can be cut off at 720p.
  addEventListener('focus', e => {
    const a = e.target?.closest?.('a[href]');
    if (!token(a)) return;
    requestAnimationFrame(() => {
      if (document.activeElement !== a || !a.matches(':focus-visible')) return;
      const rect = a.getBoundingClientRect();
      const edge = 12;
      const offset = (start, size, space) => {
        if (!size || size + 2 * edge > space) return 0;
        return start < edge ? Math.floor(start - edge) : Math.max(0, Math.ceil(start + size + edge - space));
      };
      const top = offset(rect.top, rect.height, innerHeight);
      if (top) scrollBy({top, behavior:'instant'});
      // The nearest horizontally scrolling row can clip the sides even
      // when the card is in the middle of the screen. Leave carousels
      // with script-controlled transforms or hidden overflow alone.
      for (let row = a.parentElement; row && row !== document.body; row = row.parentElement) {
        if (!row.clientWidth || row.scrollWidth <= row.clientWidth ||
            !['auto','scroll'].includes(getComputedStyle(row).overflowX)) continue;
        const x = rect.left - row.getBoundingClientRect().left - row.clientLeft;
        // WPE consumes the first arrow to scroll if the next link is
        // entirely offscreen. Centre a clipped selection so the adjacent
        // cards remain reachable with one press.
        if (offset(x, rect.width, row.clientWidth))
          row.scrollBy({left:x + (rect.width - row.clientWidth) / 2, behavior:'instant'});
        break;
      }
    });
  }, true);

  // A later key or pointer takes priority over the asynchronous reply.
  let generation = 0, timer, frame, observer;
  function stop() {
    ++generation;
    clearTimeout(timer);
    cancelAnimationFrame(frame);
    if (observer) observer.disconnect();
    observer = null;
  }
  addEventListener('keydown', e => {
    if (!e.isTrusted) return;
    stop();
    if (e.key !== 'Enter' || e.repeat) return;
    const id = token(document.activeElement?.closest('a[href]'));
    if (id) bridge.postMessage(id).catch(() => {});
  }, true);
  addEventListener('pointerdown', stop, true);
  addEventListener('pagehide', stop);
  async function restore() {
    stop();
    const ticket = generation;
    const saved = await bridge.postMessage(0).catch(() => 0);
    if (!saved || ticket !== generation) return;
    function find() {
      frame = 0;
      if (document.hidden || (document.activeElement && document.activeElement !== document.body) ||
          document.querySelector('dialog[open], [aria-modal="true"]:not([hidden])')) return stop();
      for (const a of document.links) {
        if (token(a) !== saved || !a.getClientRects().length) continue;
        a.focus({preventScroll:true, focusVisible:true});
        if (document.activeElement !== a) continue;
        a.scrollIntoView({block:'nearest', inline:'nearest', behavior:'instant'});
        return stop();
      }
    }
    // Results can arrive after pageshow. Only watch a returning page,
    // coalesce replacement batches, and bound the work on empty lists.
    observer = new MutationObserver(() => { if (!frame) frame = requestAnimationFrame(find); });
    observer.observe(document, {subtree:true, childList:true});
    timer = setTimeout(stop, 3000);
    frame = requestAnimationFrame(find);
  }
  addEventListener('pageshow', restore);
  addEventListener('popstate', restore);
})();
)JS";
    auto *injected = webkit_user_script_new_for_world(script, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, world, nullptr, nullptr);
    webkit_user_content_manager_add_script(manager, injected);
    webkit_user_script_unref(injected);
}

} // namespace web
