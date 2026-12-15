#pragma once

namespace web {
// Spatial navigation can leave a button under a fixed header or notice.
// Reveal only the focused item. The page and its choices remain intact.
constexpr const char *kTvVisibleFocus = R"JS(
// Some providers focus a whole dialog. WPE then searches outside the
// dialog for a spatial neighbour. Let the first arrow enter its button
// row. Never activate a choice or move focus out of a field.
window.addEventListener('keydown', event => {
  if (!event.isTrusted || event.defaultPrevented || event.repeat || event.isComposing ||
      event.altKey || event.ctrlKey || event.metaKey || event.shiftKey || document.hidden ||
      !['ArrowDown','ArrowUp','ArrowLeft','ArrowRight'].includes(event.key)) return;
  const dialog = document.activeElement;
  const modal = 'dialog[open], [aria-modal="true"]';
  if (dialog !== event.target || !dialog?.matches(modal) || dialog.isContentEditable ||
      dialog.hasAttribute('aria-activedescendant') ||
      dialog.querySelector('input,textarea,select,iframe,[contenteditable],[aria-activedescendant],' +
                           '[role="textbox"],[role="listbox"],[role="radiogroup"],[role="combobox"],' +
                           '[role="slider"],[role="menu"],[role="tablist"]')) return;
  // The visual order may be the reverse of DOM order. Only handle a
  // single row and enter at its reading edge.
  const rtl = getComputedStyle(dialog).direction === 'rtl';
  let first, start, middle;
  for (const button of dialog.querySelectorAll('button:enabled')) {
    if (button.tabIndex < 0 || button.closest(modal) !== dialog ||
        button.closest('[hidden],[inert],[aria-hidden="true"],[aria-disabled="true"]')) continue;
    const r = button.getBoundingClientRect();
    if (!r.width || !r.height || getComputedStyle(button).opacity === '0' ||
        !button.contains(document.elementFromPoint(r.x + r.width/2, r.y + r.height/2)))
      continue;
    if (!first) middle = r.top + r.height / 2;
    if (middle < r.top || middle > r.bottom) return;
    const edge = rtl ? -r.right : r.left;
    if (!first || edge < start) { first = button; start = edge; }
  }
  if (!first) return;
  first.focus({preventScroll:true, focusVisible:true});
  if (document.activeElement === first) event.preventDefault();
});

document.addEventListener('focusin', event => {
  const target = event.target;
  if (!(target instanceof Element)) return;
  requestAnimationFrame(() => {
    if (document.activeElement !== target || !target.matches(':focus-visible')) return;
    const r = target.getBoundingClientRect(), height = innerHeight;
    if (!r.width || !r.height || r.height > height / 2) return;
    if (r.top > height / 3 && r.bottom < 2 * height / 3) return;
    const x = r.left + r.width / 2;
    for (const y of [r.bottom - 1, r.top + 1]) {
      let node = document.elementFromPoint(x, y);
      if (!node || target.contains(node)) continue;
      for (; node && !node.contains(target); node = node.parentElement) {
        const position = getComputedStyle(node).position;
        if (position !== 'fixed' && position !== 'sticky') continue;
        const bar = node.getBoundingClientRect();
        if (bar.height > height / 2) continue;
        const dy = bar.bottom >= height - 1 ? r.bottom - bar.top + 12 :
                   bar.top <= 1 ? r.top - bar.bottom - 12 : 0;
        if (!dy) continue;
        window.scrollBy({top: dy, behavior: 'instant'});
        return;
      }
    }
  });
}, true);
)JS";

constexpr const char *kInitScript = R"JS(
(() => {
  const injectStyle = () => {
    const root = document.head || document.documentElement;
    if (!root) return;
    if (document.getElementById('streamhub-css')) return;
    let css = '::-webkit-scrollbar{display:none!important;width:0!important;height:0!important;}'
            + '*{scrollbar-width:none!important;}';
    const h = location.hostname;
    const host = domain => h === domain || h.endsWith('.' + domain);
    if (host('bbc.co.uk') && location.pathname.startsWith('/iplayer')) {
      css += '#orbit-header,#orb-banner,#orb-footer,.orbit-footer,[data-bbc-container="nav"],.orb-nav-section{display:none!important;}';
    } else if (host('primevideo.com') || host('amazon.com') || host('amazon.co.uk')) {
      css += '#navFooter,.dv-footer,footer,[data-testid="upsell-banner"],#pv-nav-upsell{display:none!important;}';
    } else if (host('netflix.com')) {
      css += '.member-footer,.site-footer-wrapper{display:none!important;}';
    } else if (host('disneyplus.com')) {
      css += 'footer,#footer,.app-banner{display:none!important;}';
    } else if (host('max.com')) {
      css += 'footer{display:none!important;}';
    } else if (host('tv.apple.com')) {
      css += '#ac-globalnav,#ac-globalfooter,footer{display:none!important;}';
    } else if (host('itv.com')) {
      css += 'footer,[data-testid="footer"]{display:none!important;}';
    }
    const s = document.createElement('style');
    s.id = 'streamhub-css';
    s.textContent = css;
    root.appendChild(s);
  };
  document.addEventListener('DOMContentLoaded', injectStyle, { once: true });
  injectStyle();
})();
)JS";

// Standalone TV apps keep their provider's sign-in, search and consent UI.
// Only the TV playback behavior is shared with the original Hub wrapper.
constexpr const char *kTvPlayback = R"JS(
(() => {
  if (!window.__streamhubAutoFs) {
    window.__streamhubAutoFs = true;
    document.addEventListener('play', (e) => {
      const v = e.target;
      if (!v || v.tagName !== 'VIDEO' || document.fullscreenElement) return;
      if (v.muted || (v.videoWidth && v.videoWidth < 320)) return;
      const target = v.closest('#smp-wrapper, .p_playerContainer, .webPlayerUIContainer, .dv-player-fullscreen, .watch-video, .btm-media-player, [data-testid="player-container"]') || v;
      if (target && target.requestFullscreen) target.requestFullscreen()?.catch(() => {});
    }, true);
  }
})();
)JS";

// On WPE, a media key may reach the DOM without invoking Media Session.
// Preserve the site's first chance at it. Never start a fresh preview or
// guess between multiple players, and don't retain detached video elements.
constexpr const char *kTvMediaKeys = R"JS(
(() => {
  const pending = new WeakMap();
  window.addEventListener('keydown', e => {
    if (!e.isTrusted || e.defaultPrevented || e.repeat || e.isComposing || document.hidden) return;
    // evdev KEY_PLAYPAUSE and KEY_PLAY can both be XF86AudioPlay.
    const toggle = e.key === 'MediaPlayPause' ||
      (e.code === 'MediaPlayPause' && (e.key === 'MediaPlay' || e.key === 'Unidentified'));
    if (!toggle && e.key !== 'MediaPlay' && e.key !== 'MediaPause') return;
    const eligible = Array.from(document.querySelectorAll('video,audio')).filter(v =>
      !v.error && !v.ended && (!v.paused || v.played.length));
    const playing = eligible.filter(v => !v.paused);
    const players = playing.length ? playing : eligible;
    if (players.length !== 1) return;
    const v = players[0];
    const pause = toggle ? !v.paused : e.key === 'MediaPause';
    if (v.paused !== pause) pending.set(e, {v, pause, src:v.currentSrc});
  }, true);
  // A stopped event never reaches this phase. Defer until later window
  // listeners and native actions have had a chance to update the player.
  window.addEventListener('keydown', e => {
    const action = pending.get(e);
    if (!action) return;
    const {v, pause, src} = action;
    setTimeout(() => {
      if (e.defaultPrevented || document.hidden || !v.isConnected || v.error || v.ended ||
          v.currentSrc !== src || v.paused === pause) return;
      if (pause) v.pause();
      else v.play()?.catch(() => {});
    }, 0);
  });
})();
)JS";
} // namespace web
