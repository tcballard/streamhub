#pragma once

#include <wpe/webkit.h>

namespace web {

// Rebuilding programme results destroys the previously focused DOM node.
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
  const itv = location.protocol === 'https:' && /^(www\.)?itv\.com$/.test(location.hostname);
  if (!itv && !/^\/iplayer(?:\/|$)/.test(location.pathname)) return;
  const bridge = window.webkit.messageHandlers.streamhubReturn;
  const card = a => a && a.origin === location.origin && (itv
    ? /^\/watch\//.test(a.pathname) && a.closest('main section')
    : /^\/iplayer\/episodes?\//.test(a.pathname));
  const token = (a, headings = new Map()) => {
    if (!card(a)) return 0;
    // A film can appear in several rows. Include the row's heading, never
    // the changing position of the link. Read each heading once per scan.
    const row = a.closest('section');
    if (row && !headings.has(row)) {
      const title = row.querySelector('h2,h3,[role="heading"]');
      headings.set(row, title && !card(title.closest('a[href]')) ? title.textContent.trim().slice(0, 160) : '');
    }
    const heading = headings.get(row);
    if (itv && !heading) return 0;
    const key = heading ? a.pathname + '\0' + heading : a.pathname;
    let hash = 2166136261;
    for (const c of key) hash = Math.imul(hash ^ c.charCodeAt(0), 16777619);
    return (hash & 0x7fffffff) || 1;
  };

  // Spatial navigation and scrollIntoView expose the link's box. The
  // programme's focus ring extends beyond it and can be cut off at 720p.
  addEventListener('focus', e => {
    const a = e.target?.closest?.('a[href]');
    if (!card(a)) return;
    requestAnimationFrame(() => {
      if (document.activeElement !== a || !a.matches(':focus-visible')) return;
      const rect = a.getBoundingClientRect();
      const edge = 12;
      const offset = (start, size, space) => {
        if (!size || size + 2 * edge > space) return 0;
        return start < edge ? Math.floor(start - edge) : Math.max(0, Math.ceil(start + size + edge - space));
      };
      // iPlayer search adds a taller preview after focus settles without
      // changing the anchor's box. Make room before the preview opens
      // instead of scrolling a second time or polling the page.
      const preview = /^\/iplayer\/search(?:\/|$)/.test(location.pathname) &&
        rect.height <= innerHeight / 2 &&
        (rect.top < innerHeight / 4 || rect.bottom > 3 * innerHeight / 4);
      const top = preview ? Math.round((rect.top + rect.bottom - innerHeight) / 2)
                          : offset(rect.top, rect.height, innerHeight);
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
  let generation = 0, timer, frame, observer, pager, turning;
  function stop() {
    ++generation;
    pager = turning = null;
    clearTimeout(timer);
    cancelAnimationFrame(frame);
    if (observer) observer.disconnect();
    observer = null;
  }
  addEventListener('keydown', e => {
    if (!e.isTrusted) return;
    const page = pager;
    stop();
    if (e.key !== 'Enter' || e.repeat) return;
    if (page && document.activeElement === page.next) {
      // Let the provider handle Select. Only adjust its initial selection
      // if it actually changes pages and reveals the original card.
      turning = page;
      timer = setTimeout(stop, 2000);
      return;
    }
    const id = token(document.activeElement?.closest('a[href]'));
    if (id) bridge.postMessage(id).catch(() => {});
  }, true);
  addEventListener('pointerdown', stop, true);
  addEventListener('wheel', stop, {capture:true, passive:true});
  addEventListener('pagehide', stop);
  addEventListener('focusin', e => {
    if (!turning || e.target === turning.next) return;
    const {list, target} = turning;
    stop();
    // The first slot can also be a live channel or a collection link.
    if (!list.contains(e.target) || !e.target.matches('a[href]') || e.target.isContentEditable) return;
    frame = requestAnimationFrame(() => {
      if (document.hidden || document.activeElement !== e.target || hasModal() ||
          !list.contains(target) || !card(target) || target.tabIndex < 0 ||
          target.closest('[inert],[aria-hidden="true"]')) return;
      target.focus({preventScroll:true, focusVisible:true});
    });
  }, true);

  // Some carousels reset to page one on Back. Never activate anything
  // or focus a hidden film. Focusing the last visible item reveals the
  // provider's Next button. Leave it to the viewer to turn the page.
  function offerNext(target) {
    const list = target.closest('ul');
    const row = list?.closest('section');
    if (!row || target.tabIndex >= 0 || list.closest('[inert],[aria-hidden="true"]')) return false;
    const next = row.querySelector('[role="button"][aria-label*="next" i]');
    if (!next || next.tabIndex < 0 || next.closest('[inert],[aria-disabled="true"],[aria-hidden="true"]')) return false;
    let edge;
    for (const link of list.querySelectorAll('a[href]')) {
      if (link === target) break;
      if (card(link) && link.tabIndex >= 0 && !link.closest('[inert],[aria-hidden="true"]')) edge = link;
    }
    if (!edge) return false;
    edge.focus({preventScroll:true, focusVisible:true});
    if (document.activeElement !== edge) return false;
    edge.scrollIntoView({block:'nearest', inline:'nearest', behavior:'instant'});
    stop();
    next.focus({preventScroll:true, focusVisible:true});
    if (document.activeElement === next) pager = {list, target, next};
    return true;
  }
  function hasModal() {
    // Leave a foreground consent frame alone, including cross-origin
    // frames. Only check its outer box, never its contents.
    const front = document.elementFromPoint(innerWidth / 2, innerHeight / 2);
    if (front?.localName === 'iframe') {
      const r = front.getBoundingClientRect();
      if (r.width >= innerWidth * .9 && r.height >= innerHeight * .9) return true;
    }
    // Some sites leave hidden dialog templates mounted on every page.
    const prompts = 'dialog[open],[aria-modal="true"],[role="dialog"],[role="alertdialog"]';
    for (const el of document.querySelectorAll(prompts)) {
      if (el.closest('[hidden],[inert],[aria-hidden="true"]') || !el.getClientRects().length) continue;
      const r = el.getBoundingClientRect();
      if (r.bottom > 0 && r.right > 0 && r.left < innerWidth && r.top < innerHeight &&
          getComputedStyle(el).visibility !== 'hidden') return true;
    }
    return false;
  }
  async function restore(event) {
    stop();
    const ticket = generation;
    const path = location.pathname;
    // A same-document Back can precede removal of the outgoing control.
    const outgoing = event.type === 'popstate' ? document.activeElement : null;
    const saved = await bridge.postMessage(0).catch(() => 0);
    if (!saved || ticket !== generation) return;
    function find() {
      frame = 0;
      if (document.hidden || path !== location.pathname || hasModal()) return stop();
      const active = document.activeElement;
      if (active && active !== document.body) {
        if (active !== outgoing || active.matches('input,textarea,select,iframe') || active.isContentEditable)
          stop();
        return;
      }
      const headings = new Map();
      for (const a of document.links) {
        if (token(a, headings) !== saved || !a.getClientRects().length || a.closest('[inert]')) continue;
        if (a.closest('[aria-hidden="true"]')) {
          if (offerNext(a)) return;
          continue;
        }
        a.focus({preventScroll:true, focusVisible:true});
        if (document.activeElement !== a) continue;
        a.scrollIntoView({block:'nearest', inline:'nearest', behavior:'instant'});
        return stop();
      }
    }
    // Results can arrive after pageshow. Only watch a returning page,
    // coalesce replacement batches, and bound the work on empty lists.
    observer = new MutationObserver(() => { if (!frame) frame = requestAnimationFrame(find); });
    observer.observe(document, {subtree:true, childList:true,
      attributeFilter:['hidden','aria-hidden','inert','href']});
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
