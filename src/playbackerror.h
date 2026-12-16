#pragma once

#include <QCoreApplication>
#include <QString>

// The API, HLS manifest and media tracks can independently refuse playback.
// Use the same messages and retry policy regardless of which one failed.
namespace playback {
inline bool isRefusal(int status) {
    return status == 401 || status == 403 || status == 407 || status == 429 || status == 451;
}

inline QString refusalMessage(int status) {
    switch (status) {
    case 401:
    case 407: return QCoreApplication::translate("MpvItem", "Authentication required (%1).").arg(status);
    case 403: return QCoreApplication::translate("MpvItem", "The video service denied access (403).");
    case 429: return QCoreApplication::translate("MpvItem", "Too many requests. Try again later (429).");
    case 451: return QCoreApplication::translate("MpvItem", "This video is unavailable (451).");
    default: return {};
    }
}
} // namespace playback
