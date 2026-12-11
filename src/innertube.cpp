#include "innertube.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <QUrlQuery>
#include <QVariantMap>
#include <algorithm>

namespace {

QString readText(const QJsonObject &obj) {
    if (obj.contains("simpleText"))
        return obj.value("simpleText").toString();
    const QJsonArray runs = obj.value("runs").toArray();
    QString out;
    for (const QJsonValue &r : runs)
        out += r.toObject().value("text").toString();
    return out;
}

void collectVideoRenderers(const QJsonValue &val, QVariantList &out, int limit) {
    if (out.size() >= limit)
        return;

    if (val.isArray()) {
        const QJsonArray arr = val.toArray();
        for (const QJsonValue &elem : arr) {
            collectVideoRenderers(elem, out, limit);
            if (out.size() >= limit)
                return;
        }
        return;
    }

    if (!val.isObject())
        return;

    const QJsonObject obj = val.toObject();

    // 2025/2026 YouTube Home / Subscriptions feed uses lockupViewModel.
    if (obj.contains("lockupViewModel")) {
        const QJsonObject lm = obj.value("lockupViewModel").toObject();
        const QString id = lm.value("contentId").toString();
        const QString ctype = lm.value("contentType").toString();
        if (!id.isEmpty() && (ctype.isEmpty() || ctype == "LOCKUP_CONTENT_TYPE_VIDEO")) {
            const QJsonObject meta = lm.value("metadata").toObject().value("lockupMetadataViewModel").toObject();
            const QString title = meta.value("title").toObject().value("content").toString();

            QString channel;
            QString views;
            const QJsonArray rows = meta.value("metadata").toObject()
                                        .value("contentMetadataViewModel").toObject()
                                        .value("metadataRows").toArray();
            if (rows.size() >= 1) {
                const QJsonArray parts = rows[0].toObject().value("metadataParts").toArray();
                if (!parts.isEmpty())
                    channel = parts[0].toObject().value("text").toObject().value("content").toString();
            }
            if (rows.size() >= 2) {
                const QJsonArray parts = rows[1].toObject().value("metadataParts").toArray();
                if (!parts.isEmpty())
                    views = parts[0].toObject().value("text").toObject().value("content").toString();
            }

            QString duration;
            const QJsonArray overlays = lm.value("contentImage").toObject()
                                            .value("thumbnailViewModel").toObject()
                                            .value("overlays").toArray();
            for (const QJsonValue &ov : overlays) {
                const QJsonArray badges = ov.toObject()
                                              .value("thumbnailBottomOverlayViewModel").toObject()
                                              .value("badges").toArray();
                for (const QJsonValue &bv : badges) {
                    const QString t = bv.toObject().value("thumbnailBadgeViewModel").toObject().value("text").toString();
                    if (!t.isEmpty()) {
                        duration = t;
                        break;
                    }
                }
                if (!duration.isEmpty())
                    break;
            }
            if (duration.isEmpty())
                duration = QStringLiteral("LIVE");

            QVariantMap item;
            item.insert("id", id);
            item.insert("title", title.isEmpty() ? QStringLiteral("Untitled") : title);
            item.insert("channel", channel);
            item.insert("duration", duration);
            item.insert("views", views);
            item.insert("thumbnail", QString("https://i.ytimg.com/vi/%1/mqdefault.jpg").arg(id));
            item.insert("heroThumbnail", QString("https://i.ytimg.com/vi/%1/hqdefault.jpg").arg(id));
            item.insert("url", QString("https://www.youtube.com/watch?v=%1").arg(id));
            out.append(item);
            return;
        }
    }

    for (const char *key : {"videoRenderer", "gridVideoRenderer", "playlistVideoRenderer", "compactVideoRenderer"}) {
        if (obj.contains(key)) {
            const QJsonObject vr = obj.value(key).toObject();
            const QString id = vr.value("videoId").toString();
            if (!id.isEmpty()) {
                const QString title = readText(vr.value("title").toObject());
                QString channel = readText(vr.value("ownerText").toObject());
                if (channel.isEmpty())
                    channel = readText(vr.value("shortBylineText").toObject());
                if (channel.isEmpty())
                    channel = readText(vr.value("longBylineText").toObject());
                QString duration = readText(vr.value("lengthText").toObject());
                if (duration.isEmpty())
                    duration = QStringLiteral("LIVE");
                QString views = readText(vr.value("shortViewCountText").toObject());
                if (views.isEmpty())
                    views = readText(vr.value("viewCountText").toObject());

                QVariantMap item;
                item.insert("id", id);
                item.insert("title", title.isEmpty() ? QStringLiteral("Untitled") : title);
                item.insert("channel", channel);
                item.insert("duration", duration);
                item.insert("views", views);
                item.insert("thumbnail", QString("https://i.ytimg.com/vi/%1/mqdefault.jpg").arg(id));
                item.insert("heroThumbnail", QString("https://i.ytimg.com/vi/%1/hqdefault.jpg").arg(id));
                item.insert("url", QString("https://www.youtube.com/watch?v=%1").arg(id));
                out.append(item);
                return;
            }
        }
    }

    for (auto it = obj.begin(); it != obj.end(); ++it) {
        collectVideoRenderers(it.value(), out, limit);
        if (out.size() >= limit)
            return;
    }
}

} // namespace

QString InnerTube::extractVideoId(const QString &urlOrId) {
    const QString s = urlOrId.trimmed();
    if (s.size() == 11 && !s.contains('/') && !s.contains('.'))
        return s;

    const QUrl url(s);
    if (url.isValid()) {
        const QString v = QUrlQuery(url).queryItemValue("v");
        if (!v.isEmpty())
            return v;
        if (url.host().contains("youtu.be")) {
            const QString seg = url.path().section('/', 1, 1);
            if (!seg.isEmpty())
                return seg;
        }
        static const QRegularExpression shortsRe("/(?:shorts|embed|live)/([A-Za-z0-9_-]{11})");
        const auto m = shortsRe.match(url.path());
        if (m.hasMatch())
            return m.captured(1);
    }
    return {};
}

QByteArray InnerTube::buildPlayerPayload(const QString &videoId) {
    QJsonObject client;
    client.insert("clientName", "ANDROID_VR");
    client.insert("clientVersion", "1.60.19");
    client.insert("androidSdkVersion", 32);
    client.insert("hl", "en");
    client.insert("gl", "US");

    QJsonObject context;
    context.insert("client", client);

    QJsonObject root;
    root.insert("videoId", videoId);
    root.insert("context", context);
    root.insert("contentCheckOk", true);
    root.insert("racyCheckOk", true);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QByteArray InnerTube::buildBrowsePayload(const QString &browseId) {
    QJsonObject client;
    client.insert("clientName", "WEB");
    client.insert("clientVersion", "2.20250101.00.00");
    client.insert("hl", "en");
    client.insert("gl", "US");

    QJsonObject context;
    context.insert("client", client);

    QJsonObject root;
    root.insert("browseId", browseId);
    root.insert("context", context);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QByteArray InnerTube::buildSearchPayload(const QString &query) {
    // ANDROID_VR returns ~60 KB JSON vs ~785 KB for WEB (13x smaller & faster).
    QJsonObject client;
    client.insert("clientName", "ANDROID_VR");
    client.insert("clientVersion", "1.60.19");
    client.insert("androidSdkVersion", 32);
    client.insert("hl", "en");
    client.insert("gl", "US");

    QJsonObject context;
    context.insert("client", client);

    QJsonObject root;
    root.insert("query", query);
    root.insert("context", context);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

ResolvedStream InnerTube::parsePlayerJson(const QByteArray &json, int maxHeight) {
    ResolvedStream out;
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isObject()) {
        out.error = QStringLiteral("Invalid player response");
        return out;
    }

    const QJsonObject root = doc.object();
    const QJsonObject status = root.value("playabilityStatus").toObject();
    if (status.value("status").toString() != "OK") {
        out.error = status.value("reason").toString(status.value("status").toString());
        return out;
    }

    const QJsonObject sd = root.value("streamingData").toObject();
    if (sd.contains("hlsManifestUrl")) {
        out.hlsUrl = sd.value("hlsManifestUrl").toString();
    }

    // Extract English (or first available) WebVTT caption track if present.
    const QJsonArray capTracks = root.value("captions").toObject()
                                     .value("playerCaptionsTracklistRenderer").toObject()
                                     .value("captionTracks").toArray();
    for (const QJsonValue &cv : capTracks) {
        const QJsonObject cap = cv.toObject();
        const QString base = cap.value("baseUrl").toString();
        const QString lang = cap.value("languageCode").toString();
        if (base.isEmpty())
            continue;
        if (out.captionUrl.isEmpty() || lang.startsWith("en")) {
            out.captionUrl = base.contains("fmt=") ? base : (base + "&fmt=vtt");
            if (lang.startsWith("en"))
                break;
        }
    }

    int bestVideoHeight = -1;
    int bestVideoBitrate = -1;
    bool bestVideoIsAvc = false;
    int bestAudioBitrate = -1;
    QSet<int> heights;

    const QJsonArray adaptive = sd.value("adaptiveFormats").toArray();
    for (const QJsonValue &v : adaptive) {
        const QJsonObject f = v.toObject();
        const QString url = f.value("url").toString();
        if (url.isEmpty())
            continue;
        const QString mime = f.value("mimeType").toString();
        const int bitrate = f.value("bitrate").toInt();

        if (mime.startsWith("video/")) {
            const int h = f.value("height").toInt();
            if (h <= 0)
                continue;
            if (h == 1080 || h == 720 || h == 480 || h == 360)
                heights.insert(h);
            if (h > maxHeight)
                continue;
            // Prefer H.264 (avc1) for universal VA-API / A8 hardware decode, then highest resolution & bitrate.
            const bool isAvc = mime.contains("avc1");
            const bool better = (h > bestVideoHeight)
                                || (h == bestVideoHeight && isAvc && !bestVideoIsAvc)
                                || (h == bestVideoHeight && isAvc == bestVideoIsAvc && bitrate > bestVideoBitrate);
            if (better) {
                bestVideoHeight = h;
                bestVideoBitrate = bitrate;
                bestVideoIsAvc = isAvc;
                out.videoUrl = url;
                out.selectedHeight = h;
            }
        } else if (mime.startsWith("audio/")) {
            if (bitrate > bestAudioBitrate) {
                bestAudioBitrate = bitrate;
                out.audioUrl = url;
            }
        }
    }

    QList<int> sortedHeights = heights.values();
    std::sort(sortedHeights.begin(), sortedHeights.end(), std::greater<int>());
    out.availableHeights = sortedHeights;

    // Fallback to muxed formats if adaptive had nothing.
    if (out.videoUrl.isEmpty()) {
        const QJsonArray formats = sd.value("formats").toArray();
        int bestMuxedH = -1;
        for (const QJsonValue &v : formats) {
            const QJsonObject f = v.toObject();
            const QString url = f.value("url").toString();
            const int h = f.value("height").toInt();
            if (!url.isEmpty() && h <= maxHeight && h > bestMuxedH) {
                bestMuxedH = h;
                out.videoUrl = url;
                out.audioUrl.clear();
            }
        }
    }

    return out;
}

QVariantList InnerTube::parseBrowseJson(const QByteArray &json, int limit) {
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isObject())
        return {};
    QVariantList out;
    collectVideoRenderers(doc.object(), out, limit);
    return out;
}
