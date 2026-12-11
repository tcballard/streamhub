#pragma once

#include "cookiereader.h"

#include <QByteArray>
#include <QString>
#include <QVariantList>

struct ResolvedStream {
    QString videoUrl;
    QString audioUrl;
    QString hlsUrl;
    QString captionUrl;
    QList<int> availableHeights;
    int selectedHeight = 0;
    QString error;

    bool ok() const { return !videoUrl.isEmpty() || !hlsUrl.isEmpty(); }
};

class InnerTube {
public:
    static QString extractVideoId(const QString &urlOrId);
    static QByteArray buildPlayerPayload(const QString &videoId);
    static QByteArray buildBrowsePayload(const QString &browseId);
    static QByteArray buildSearchPayload(const QString &query);
    static ResolvedStream parsePlayerJson(const QByteArray &json, int maxHeight);
    static QVariantList parseBrowseJson(const QByteArray &json, int limit = 20);
};
