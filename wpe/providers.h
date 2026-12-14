#pragma once

#include <algorithm>
#include <string>
#include <string_view>

namespace web {

// Both signed-out checks and the normal browser use these fixed endpoints.
// YouTube has its own native launcher and only uses WPE as a fallback.
struct Site {
    const char *id, *url, *name;
    bool standalone = true;
    std::string appId() const { return std::string("org.omarchy.streamhub-") + id; }
};
inline constexpr Site sites[] = {
    {"iplayer", "https://www.bbc.co.uk/iplayer", "BBC iPlayer"},
    {"netflix", "https://www.netflix.com", "Netflix"},
    {"prime", "https://www.primevideo.com", "Prime Video"},
    {"disney", "https://www.disneyplus.com", "Disney+"},
    {"max", "https://play.max.com", "Max"},
    {"appletv", "https://tv.apple.com", "Apple TV+"},
    {"twitch", "https://www.twitch.tv", "Twitch"},
    {"paramount", "https://www.paramountplus.com", "Paramount+"},
    {"itvx", "https://www.itv.com", "ITVX"},
    {"plex", "https://app.plex.tv", "Plex"},
    {"jellyfin", "http://localhost:8096", "Jellyfin"},
    {"youtube", "https://www.youtube.com", "YouTube", false}
};

inline const Site *provider(std::string_view id) {
    for (const auto &site : sites)
        if (site.standalone && site.id == id) return &site;
    return nullptr;
}

inline const char *probeUrl(std::string_view id) {
    for (const auto &site : sites)
        if (site.id == id) return site.url;
    return nullptr;
}

enum class Form { TV, Phone, Tablet, Laptop, Desktop };

// Keep TV recognition consistent with the Qt player without loading Qt in
// the browser. Device-tree model and compatible strings vary across boards.
inline Form hardwareForm(std::string name) {
    for (char &c : name)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    for (const char *tag : {"apple tv", "appletv", "j42d", "j105", "j255", "j305"})
        if (name.find(tag) != std::string::npos) return Form::TV;
    if (name.find("iphone") != std::string::npos || name.rfind("apple,n61", 0) == 0)
        return Form::Phone;
    if (name.find("ipad") != std::string::npos) return Form::Tablet;
    return Form::Desktop;
}

inline Form formFactor(const char *requested, const char *session, Form fallback) {
    for (const auto *value : {requested, session}) {
        if (!value) continue;
        const std::string_view form(value);
        if (form == "phone") return Form::Phone;
        if (form == "tablet") return Form::Tablet;
        if (form == "tv") return Form::TV;
        if (form == "laptop") return Form::Laptop;
        if (form == "desktop") return Form::Desktop;
    }
    return fallback;
}

inline bool touch(Form form) { return form == Form::Phone || form == Form::Tablet; }
inline bool fillsScreen(Form form) { return touch(form) || form == Form::TV; }

// Wayland reports logical dimensions. Scale a touch page only on a dense
// panel whose compositor has not already reduced the logical screen size.
// The short edge is stable across rotation and keyboard appearance.
inline double touchZoom(Form form, int width, int height) {
    if (!touch(form)) return 1.;
    const int edge = std::min(width, height);
    const int target = form == Form::Phone ? 390 : 800;
    if (edge < target * 1.25) return 1.;
    return std::min(2., double(edge) / target);
}

struct Size { int width, height; };
inline Size windowSize(Form form, int width, int height) {
    Size size{1280, 720};
    if (form == Form::Phone) size = {390, 844};
    if (form == Form::Tablet) size = {800, 1024};
    if (form == Form::Laptop) size = {1100, 680};
    if (width > 0 && height > 0) {
        if (fillsScreen(form)) return {width, height};
        // Leave space for the desktop panel and compositor borders.
        size = {std::min(size.width, width * 9 / 10), std::min(size.height, height * 9 / 10)};
    }
    return size;
}

} // namespace web
