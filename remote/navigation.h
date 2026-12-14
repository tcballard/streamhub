#pragma once
#include "gen1.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <linux/input-event-codes.h>

// All gesture times are monotonic milliseconds. No queued actions survive
// a disconnect. Only the user's choice of pointer mode survives.
struct Navigation {
    static constexpr int doubleMs = 280, holdMs = 700;
    static constexpr int contactGapMs = 120, swipeThreshold = 28;
    bool tv, pointer;
    uint8_t mask = 0;
    bool homeHeld = false, second = false, menuHeld = false, touching = false;
    int64_t homeAt = 0, menuAt = 0, pending = -1, nextVolume = -1;
    int64_t volumeUntil = -1;
    int64_t overviewAt = -1;
    int64_t lastTouch = -1000, lastStep = -1000, lastClick = -1000;
    int x = 0, y = 0;
    int swipeKey = 0, swipeAnchor = 0;
    int64_t repeatAt = -1;

    bool swiping(int64_t now) const {
        return tv && !pointer && touching && swipeKey && now - lastTouch <= contactGapMs;
    }

    // The TV's labwc migration swallows standard volume keys in favour of
    // the physical side-button daemon. Use dedicated compositor bindings.
    int volumeKey() const {
        if (tv) return (mask & 8) ? KEY_PROG1 : KEY_PROG2;
        return (mask & 8) ? KEY_VOLUMEUP : KEY_VOLUMEDOWN;
    }

    int timeout(int64_t now) const {
        // Sleep through idle time instead of polling continuously.
        int64_t deadline = now + 2000;
        if (pending >= 0) deadline = std::min(deadline, pending);
        if ((mask & 2) && !homeHeld) deadline = std::min(deadline, homeAt + holdMs);
        if (tv && (mask & 1) && !menuHeld) deadline = std::min(deadline, menuAt + holdMs);
        if (nextVolume >= 0) deadline = std::min(deadline, nextVolume);
        if (overviewAt >= 0) deadline = std::min(deadline, overviewAt + holdMs);
        return int(std::max<int64_t>(0, deadline - now));
    }

    template <typename Output>
    void tick(int64_t now, Output &out) {
        // Only a press that began in the compositor's overview can open
        // its window menu. Never send a delayed Enter to a different app.
        if (overviewAt >= 0 && now - overviewAt >= holdMs) {
            overviewAt = -1;
            if (out.overview()) out.tap(KEY_COMPOSE); // evdev <MENU>
        }
        if (pending >= 0 && now >= pending) {
            out.tap(KEY_F13);
            pending = -1;
        }
        if ((mask & 2) && !homeHeld && now - homeAt >= holdMs) {
            homeHeld = true;
            second = false;
            out.control(tv);
        }
        if (tv && (mask & 1) && !menuHeld && now - menuAt >= holdMs) {
            menuHeld = true;
            pointer = !pointer;
            touching = false;
            out.tap(pointer ? KEY_F16 : KEY_F17);
        }
        // A dropped release must never ramp volume up indefinitely.
        if (now > volumeUntil) nextVolume = -1;
        if (nextVolume >= 0 && now >= nextVolume) {
            out.tap(volumeKey());
            nextVolume = now + 130;
        }
    }

    template <typename Output>
    void buttons(uint8_t value, int64_t now, Output &out) {
        if (value & ~32) overviewAt = -1;
        if ((value ^ mask) & 24) nextVolume = -1;
        tick(now, out);
        const uint8_t press = value & ~mask;
        const uint8_t release = mask & ~value;
        mask = value;
        if (press & 1) {
            menuAt = now;
            menuHeld = false;
            if (!tv) out.tap(KEY_ESC);
        }
        if (tv && (release & 1) && !menuHeld) out.tap(KEY_ESC);
        if (press & 2) {
            homeAt = now;
            homeHeld = false;
            second = pending >= 0;
            pending = -1;
        }
        if ((release & 2) && !homeHeld) {
            if (!tv) out.tap(KEY_HOMEPAGE);
            else if (second) out.tap(KEY_F14);
            else pending = now + doubleMs;
        }
        if (press & 4) out.tap(KEY_PLAYPAUSE);
        if ((press | release) & 24) {
            nextVolume = -1;
            if ((mask & 24) == 8 || (mask & 24) == 16) {
                out.tap(volumeKey());
                nextVolume = now + 420;
                volumeUntil = now + 1500;
            }
        }
        if ((release & 32) && overviewAt >= 0) {
            overviewAt = -1;
            if (out.overview()) out.tap(KEY_ENTER);
        }
        if ((press & 32) && !swiping(now) && now - lastClick >= 90) {
            if (tv && !pointer && mask == 32 && out.overview()) overviewAt = now;
            else out.tap(pointer ? BTN_LEFT : KEY_ENTER);
            lastClick = now;
        }
        if (!tv && (press & 64)) out.voice();
    }

    // Keep movement relative to the first contact. A further step requires
    // a deliberate reversal, a new swipe or a stationary hold. Only fresh
    // HID reports can repeat, so sleep and dropped releases cannot queue keys.
    template <typename Output>
    void swipe(int dx, int dy, int64_t now, Output &out) {
        const bool horizontal = swipeKey ? swipeKey == KEY_LEFT || swipeKey == KEY_RIGHT
                                         : std::abs(dx) >= std::abs(dy);
        const int distance = horizontal ? dx : dy;
        if (std::abs(distance) < swipeThreshold) {
            repeatAt = -1;
            return;
        }
        const int key = horizontal ? (distance > 0 ? KEY_RIGHT : KEY_LEFT)
                                   : (distance > 0 ? KEY_DOWN : KEY_UP);
        if (key != swipeKey || repeatAt < 0 || std::abs(distance - swipeAnchor) > 8) {
            if (key != swipeKey) out.tap(key);
            swipeKey = key;
            swipeAnchor = distance;
            repeatAt = now + 350;
        } else if (now >= repeatAt) {
            out.tap(key);
            repeatAt = now + 130;
        }
    }

    template <typename Output>
    void touch(bool down, int nx, int ny, int64_t now, Output &out) {
        if (down && mask == 32 && swiping(now)) {
            // Mechanical pressure does not start a second gesture.
            lastTouch = now;
            repeatAt = -1;
            return;
        }
        if (!down || (mask & 35) || now - lastClick < 100) {
            touching = false;
            return;
        }
        const bool start = !touching || now - lastTouch > contactGapMs;
        touching = true;
        lastTouch = now;
        if (start) {
            swipeKey = 0;
        } else {
            const int dx = nx - x, dy = ny - y;
            if (pointer) {
                out.move(dx * 2, dy * 2);
            } else if (tv) {
                swipe(dx, dy, now, out);
                return;
            } else {
                if (now - lastStep < 150 || (std::abs(dx) < 28 && std::abs(dy) < 28))
                    return;
                out.tap(std::abs(dx) >= std::abs(dy) ? (dx > 0 ? KEY_RIGHT : KEY_LEFT)
                                                       : (dy > 0 ? KEY_DOWN : KEY_UP));
                lastStep = now;
            }
        }
        x = nx;
        y = ny;
    }

    template <typename Output>
    void report(const uint8_t *data, size_t n, int64_t now, Output &out) {
        if (gen1::input(data, n)) {
            const auto value = gen1::buttons(data[2]);
            const bool contact = data[1] == 1 || data[1] == 2;
            // The first large movement and a mechanical click can arrive
            // together. Classify that movement before considering Select.
            if (tv && !pointer && touching && !swipeKey && value == 32 && !mask
                && contact && gen1::down(data[13]))
                touch(true, gen1::x(data), gen1::y(data), now, out);
            buttons(value, now, out);
            if (contact)
                touch(gen1::down(data[13]), gen1::x(data), gen1::y(data), now, out);
        } else if (n >= 2 && (data[0] == 1 || data[0] == 2)) {
            buttons(data[1], now, out);
        } else if (n >= 7 && (data[0] == 0x31 || data[0] == 0xf1)) {
            touch(data[2] || data[3], static_cast<int8_t>(data[3]), static_cast<int8_t>(data[4]), now, out);
        }
    }
};
