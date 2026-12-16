#pragma once

namespace web {
// Spatial navigation can leave a button under a fixed header or notice.
// Reveal only the focused item. The page and its choices remain intact.
constexpr const char *kTvVisibleFocus = R"JS(
// At 720p YouTube's consent row can sit below the dialog's viewport.
// The player underneath still sees arrows as seek commands. Enter the
// row on the first arrow, keeping selection entirely with the viewer.
(() => {
  if (!(location.hostname === 'youtube.com' || location.hostname.endsWith('.youtube.com'))) return;
  // With a transient remote keyboard, WPE may update activeElement
  // without matching :focus. Keep one visible ring until focus moves.
  let marked = false;
  const clearRing = () => {
    if (!marked) return;
    document.querySelector('[data-streamhub-ring]')?.removeAttribute('data-streamhub-ring');
    marked = false;
  };
  document.addEventListener('pointerdown', clearRing, true);
  document.addEventListener('focusin', clearRing, true);
  const navigate = event => {
    if (event.type === 'keydown' && event.key === 'Tab') clearRing();
    if (!event.isTrusted || event.defaultPrevented || event.isComposing ||
        event.altKey || event.ctrlKey || event.metaKey || event.shiftKey || document.hidden ||
        !['ArrowDown','ArrowUp','ArrowLeft','ArrowRight'].includes(event.key)) return;
    const dialog = document.elementFromPoint(innerWidth/2, innerHeight/2)?.closest('[aria-modal="true"]');
    if (!dialog?.matches('tp-yt-paper-dialog[role="dialog"]') ||
        !dialog.querySelector('a[href*="policies.google.com"]')) return;
    const active = document.activeElement;
    if (active?.isContentEditable || active?.matches('input,textarea,select,iframe,[role="textbox"],[role="slider"]')) return;
    // The third choice is a link. The footer below also contains links.
    const controls = Array.from(dialog.querySelectorAll('button:enabled,a[href]')).filter(item =>
      item.tabIndex >= 0 && item.getBoundingClientRect().width > 0 &&
      !item.closest('[hidden],[inert],[aria-hidden="true"],[aria-disabled="true"]'));
    const buttons = controls.filter(item => item.matches('button'));
    if (buttons.length < 2) return;
    const bottom = buttons[buttons.length - 1].getBoundingClientRect();
    const row = controls.filter(item => {
      const r = item.getBoundingClientRect();
      return r.height && Math.abs(r.top - bottom.top) < bottom.height/2;
    }).sort((a,b) => a.getBoundingClientRect().left - b.getBoundingClientRect().left);
    if (row.length !== 3 || row.filter(item => item.matches('button')).length < 2) return;
    const index = row.indexOf(active);
    const delta = event.key === 'ArrowLeft' ? -1 : event.key === 'ArrowRight' ? 1 : 0;
    event.stopImmediatePropagation();
    // Keep normal spatial navigation to the language and policy links.
    if (event.type === 'keyup') return;
    clearRing();
    if (dialog.contains(active) && active.matches('button,a[href]') && (index < 0 || !delta)) return;
    const first = getComputedStyle(dialog).direction === 'rtl' ? row.length - 1 : 0;
    const next = row[index < 0 ? first : Math.max(0, Math.min(index + delta, row.length - 1))];
    next.focus({focusVisible:true, preventScroll:true});
    if (document.activeElement !== next) return;
    next.setAttribute('data-streamhub-ring', '');
    marked = true;
    next.scrollIntoView({block:'center',inline:'nearest',behavior:'instant'});
    event.preventDefault();
  };
  window.addEventListener('keydown', navigate, true);
  window.addEventListener('keyup', navigate, true);
})();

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
      // YouTube can start a hidden video behind its consent and sign-in
      // dialogs. Leave fullscreen to its controls so those remain visible.
      if (location.hostname === 'youtube.com' || location.hostname.endsWith('.youtube.com')) return;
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
