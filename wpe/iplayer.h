#pragma once

#include <string_view>

namespace web {

// The published launcher and the Hub's web pane share this top-frame script.
// BBC's own account and search controls live inside the global Orbit banner.
// Keep their handlers, keyboard order and drawers intact in the iPlayer row.
inline constexpr char kIPlayerLayout[] = R"JS(
(() => {
  if (location.protocol !== 'https:' ||
      !['www.bbc.co.uk', 'bbc.co.uk'].includes(location.hostname) ||
      !/^\/iplayer(?:\/|$)/.test(location.pathname)) return;
  const install = () => {
    const root = document.head || document.documentElement;
    if (!root) return false;
    if (document.getElementById('streamhub-iplayer')) return true;
    const style = document.createElement('style');
    style.id = 'streamhub-iplayer';
    style.textContent = `
      #orb-banner #homepage-link, #orb-banner .orbit-header-links,
      #orbit-more-button, #orbit-more-drawer, #orb-footer, .orbit-footer {
        display: none !important;
      }
      /* Let clicks through the empty area to the iPlayer logo and menu. */
      #orb-banner {
        position: absolute; width: 100%; pointer-events: none;
      }
      #orb-header { background: transparent !important; }
      #orb-header .orb-nav-pri-container { justify-content: flex-end; }
      #orb-header .orb-nav-blocks { position: absolute; left: 0; pointer-events: auto; }
      #orb-header .orbit-header-left, #orb-header .orbit-header-right {
        pointer-events: auto; width: auto; padding: 0; margin: 0;
      }
      #orb-header .orbit-header-left::after { display: none; }
      #orb-header .orbit-module-idcta { width: 48px; }
      #orb-header #idcta-link { justify-content: center; }
      #orbit-drawer-container { position: absolute; width: 100%; top: 64px; }
      #tviplayer .navigation__header { padding-right: 112px; }
      @media (min-width: 56.25em) {
        #tviplayer .navigation__header { padding-right: 0; }
        #tviplayer .navigation__container { padding-right: 120px; }
      }
      @media (min-width: 63em) {
        #orb-header .orbit-module-idcta { width: 112px; }
        #tviplayer .navigation__container { padding-right: 184px; }
      }
      @media (min-width: 80em) {
        #orb-header #orbit-search-button { box-sizing: border-box; width: 160px; }
        #tviplayer .navigation__container { padding-right: 296px; }
      }
    `;
    root.appendChild(style);
    return true;
  };
  if (!install()) {
    // At document creation the parser may not have created <html> yet.
    const observer = new MutationObserver(() => {
      if (install()) observer.disconnect();
    });
    observer.observe(document, {childList: true});
  }
})();
)JS";

inline const char *iPlayerLayout(const char *providerId, bool diagnostic) {
    return !diagnostic && (!providerId || std::string_view(providerId) == "iplayer")
        ? kIPlayerLayout : nullptr;
}

} // namespace web
