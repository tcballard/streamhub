#pragma once

#include <QString>

struct YouTubeAuth {
    QString cookieHeader;
    QString sapisid;

    bool valid() const { return !cookieHeader.isEmpty() && !sapisid.isEmpty(); }
};

class CookieReader {
public:
    // Read YouTube cookies directly in C++ from Chromium, Chrome, or Firefox.
    // Supported specs: "chromium", "chromium+gnomekeyring", "chrome", "chrome+gnomekeyring", "firefox".
    static YouTubeAuth readYouTubeAuth(const QString &browserSpec);

    // Compute YouTube InnerTube SAPISIDHASH Authorization header value.
    static QString makeSapisidHash(const QString &sapisid, qint64 unixSeconds = 0);
};
