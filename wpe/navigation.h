#pragma once

#include <glib.h>
#include <wpe/wpe-platform.h>
#include <cmath>
#include "providers.h"

namespace web {

enum class Action { Pass, Quit, Back, Forward, Reload, LeaveVideo, ToggleFullscreen };

inline Action action(guint key, unsigned mods, bool htmlFullscreen, bool history) {
    const bool ctrl = mods & WPE_MODIFIER_KEYBOARD_CONTROL;
    const bool alt = mods & WPE_MODIFIER_KEYBOARD_ALT;
    if ((ctrl && (key == WPE_KEY_q || key == WPE_KEY_Q)) || (alt && key == WPE_KEY_F4))
        return Action::Quit;
    if (key == WPE_KEY_F11) return htmlFullscreen ? Action::LeaveVideo : Action::ToggleFullscreen;
    if (key == WPE_KEY_Menu || key == WPE_KEY_Back) {
        if (htmlFullscreen) return Action::LeaveVideo;
        return history ? Action::Back : Action::Quit;
    }
    if (key == WPE_KEY_Escape && !htmlFullscreen)
        return history ? Action::Back : Action::Quit;
    // The phone sends XF86Back, XF86Forward and F5. Backspace belongs to
    // editable fields, including password inputs.
    if (alt && key == WPE_KEY_Left) return Action::Back;
    if (key == WPE_KEY_Forward || (alt && key == WPE_KEY_Right)) return Action::Forward;
    if (key == WPE_KEY_F5 || key == WPE_KEY_Refresh || key == WPE_KEY_Reload
        || (ctrl && (key == WPE_KEY_r || key == WPE_KEY_R))) return Action::Reload;
    return Action::Pass;
}

// Reserve only the far left edge on touch devices. The entire sequence
// belongs to either WebKit or the gesture, so a swipe cannot tap a card.
struct EdgeBack {
    guint32 sequence = 0, started = 0;
    double originX = 0, originY = 0;
    bool tracking = false, cancelled = false;

    bool event(WPEEventType type, guint32 id, guint32 time, double x, double y, bool &back) {
        back = false;
        if (type == WPE_EVENT_TOUCH_DOWN) {
            if (tracking) {
                cancelled = true;
                return false;
            }
            if (x < 0 || x > 14) return false;
            tracking = true;
            cancelled = false;
            sequence = id;
            started = time;
            originX = x;
            originY = y;
            return true;
        }
        if (!tracking || id != sequence) return false;
        if (std::abs(y - originY) > 44 || time - started > 900) cancelled = true;
        if (type == WPE_EVENT_TOUCH_UP || type == WPE_EVENT_TOUCH_CANCEL) {
            back = type == WPE_EVENT_TOUCH_UP && !cancelled && x - originX >= 72;
            tracking = false;
        }
        return true;
    }
};

inline bool endpoint(std::string_view url, std::string_view base) {
    return url.compare(0, base.size(), base) == 0
        && (url.size() == base.size() || url[base.size()] == '/'
            || url[base.size()] == '?' || url[base.size()] == '#');
}

inline const char *page(const char *expected, const char *uri) {
    if (!uri || !expected) return "other";
    if (endpoint(uri, "https://consent.youtube.com")
        || endpoint(uri, "https://consent.google.com")
        || endpoint(uri, "https://consent.bbc.co.uk")) return "consent";
    return endpoint(uri, expected) ? "service" : "other";
}

} // namespace web
