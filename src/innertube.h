#pragma once

#include "cookiereader.h"

#include <QByteArray>
#include <QUrl>
#include <QString>
#include <QVariantList>

struct ResolvedStream {
    QString videoUrl;
    QString audioUrl;
    QString hlsUrl;
    QString captionUrl;
    QList<int> availableHeights;
    int selectedHeight = 0;
    int expiresInSeconds = -1; // Missing lifetime. Zero means do not reuse.
    bool refused = false;
    QString error;

    bool ok() const { return !videoUrl.isEmpty() || !hlsUrl.isEmpty(); }
};

class InnerTube {
public:
    static constexpr const char *kVisionOsUserAgent =
        "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 "
        "(KHTML, like Gecko) Version/26.0 Safari/605.1.15";

    static QString extractVideoId(const QString &urlOrId);
    static QString extractVisitorData(const QByteArray &swJsData);
    static QByteArray buildPlayerPayload(const QString &videoId, const QString &visitorData = {});
    static QByteArray buildBrowsePayload(const QString &browseId);
    static QByteArray buildSearchPayload(const QString &query);
    static ResolvedStream parsePlayerJson(const QByteArray &json, int maxHeight, bool preferAvc = false);
    static ResolvedStream parseHlsManifest(const QByteArray &m3u8, int maxHeight,
                                           const QString &captionUrl = {}, const QUrl &base = {},
                                           bool preferAvc = false);
    static QVariantList parseBrowseJson(const QByteArray &json, int limit = 20);
};
