#include "innertube.h"

#include <QHash>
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

bool isVideoId(const QString &id) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9_-]{11}\\z"));
    return id.size() == 11 && pattern.match(id).hasMatch();
}

// Only network media issued by the service belongs in a player response.
// Never round-trip absolute signed URLs through QUrl's normalizing formatter.
QString trackUrl(const QString &track, const QUrl &base = {}) {
    if (track.isEmpty()) return {};
    const QUrl uri(track, QUrl::StrictMode);
    if (!uri.isValid()) return {};
    const auto absolute = uri.isRelative() ? base.resolved(uri) : uri;
    if (!absolute.isValid() || absolute.scheme() != "https" || absolute.host().isEmpty()
        || !absolute.userInfo().isEmpty()) return {};
    if (!uri.isRelative()) return track;
    // Relative HLS tracks can also have signed queries. Resolving the path
    // must not change percent-escape case or decode unreserved query bytes.
    const auto query = track.indexOf('?');
    if (query >= 0 && !QStringView(track).first(query).contains('#'))
        return absolute.toString(QUrl::RemoveQuery | QUrl::RemoveFragment | QUrl::FullyEncoded) + track.mid(query);
    return absolute.toString(QUrl::FullyEncoded);
}

QString captionTrack(QString url) {
    static const QRegularExpression format(QStringLiteral("[?&]fmt=([^&#]*)"));
    const auto match = format.match(url);
    if (match.hasMatch())
        return url.replace(match.capturedStart(1), match.capturedLength(1), "vtt");
    const auto fragment = url.indexOf('#');
    const auto end = fragment < 0 ? url.size() : fragment;
    const auto query = url.indexOf('?');
    return url.insert(end, query >= 0 && query < end ? "&fmt=vtt" : "?fmt=vtt");
}

QString readText(const QJsonObject &obj) {
    if (obj.contains("simpleText"))
        return obj.value("simpleText").toString();
    const QJsonArray runs = obj.value("runs").toArray();
    QString out;
    for (const QJsonValue &r : runs)
        out += r.toObject().value("text").toString();
    return out;
}

QString durationBadge(const QString &text) {
    if (text == "LIVE" || text == "LIVE NOW") return QStringLiteral("LIVE");
    static const QRegularExpression time(QStringLiteral("\\A\\d+:\\d{2}(?::\\d{2})?\\z"));
    return time.match(text).hasMatch() ? text : QString();
}

QString videoDuration(const QJsonObject &video) {
    const auto length = readText(video.value("lengthText").toObject());
    if (!length.isEmpty()) return length;
    for (const auto &entry : video.value("thumbnailOverlays").toArray()) {
        const auto badge = entry.toObject().value("thumbnailOverlayTimeStatusRenderer").toObject();
        if (badge.value("style").toString() == "LIVE") return QStringLiteral("LIVE");
        const auto text = durationBadge(readText(badge.value("text").toObject()));
        if (!text.isEmpty()) return text;
    }
    for (const auto &entry : video.value("badges").toArray()) {
        const auto badge = entry.toObject().value("metadataBadgeRenderer").toObject();
        if (badge.value("style").toString() == "BADGE_STYLE_TYPE_LIVE_NOW") return QStringLiteral("LIVE");
    }
    return {};
}

void collectVideoRenderers(const QJsonValue &val, QVariantList &out, QSet<QString> &seen, int limit) {
    if (out.size() >= limit)
        return;

    if (val.isArray()) {
        const QJsonArray arr = val.toArray();
        for (const QJsonValue &elem : arr) {
            collectVideoRenderers(elem, out, seen, limit);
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
        if (isVideoId(id) && (ctype.isEmpty() || ctype == "LOCKUP_CONTENT_TYPE_VIDEO")) {
            if (seen.contains(id)) return;
            seen.insert(id);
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
                    const auto badge = bv.toObject().value("thumbnailBadgeViewModel").toObject();
                    duration = durationBadge(badge.value("text").toString());
                    if (!duration.isEmpty()) break;
                }
                if (!duration.isEmpty())
                    break;
            }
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
            if (isVideoId(id)) {
                if (seen.contains(id)) return;
                seen.insert(id);
                const QString title = readText(vr.value("title").toObject());
                QString channel = readText(vr.value("ownerText").toObject());
                if (channel.isEmpty())
                    channel = readText(vr.value("shortBylineText").toObject());
                if (channel.isEmpty())
                    channel = readText(vr.value("longBylineText").toObject());
                const auto duration = videoDuration(vr);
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
        collectVideoRenderers(it.value(), out, seen, limit);
        if (out.size() >= limit)
            return;
    }
}

} // namespace

QString InnerTube::extractVideoId(const QString &urlOrId) {
    const QString s = urlOrId.trimmed();
    if (isVideoId(s))
        return s;

    const QUrl url(s);
    if (!url.isValid() || (url.scheme() != "https" && url.scheme() != "http")) return {};
    const auto host = url.host();
    QString id;
    if (host == "youtu.be" || host == "www.youtu.be") {
        id = url.path().section('/', 1, 1);
    } else if (host == "youtube.com" || host.endsWith(".youtube.com")
               || host == "youtube-nocookie.com" || host == "www.youtube-nocookie.com") {
        const auto prefix = url.path().section('/', 1, 1);
        if (prefix == "watch") id = QUrlQuery(url).queryItemValue("v");
        else if (prefix == "shorts" || prefix == "embed" || prefix == "live")
            id = url.path().section('/', 2, 2);
    }
    return isVideoId(id) ? id : QString();
}

QString InnerTube::extractVisitorData(const QByteArray &swJsData) {
    static const QRegularExpression re(QStringLiteral("\"(Cg[A-Za-z0-9_%-]{20,})\""));
    const auto m = re.match(QString::fromUtf8(swJsData));
    return m.hasMatch() ? m.captured(1) : QString();
}

QByteArray InnerTube::buildPlayerPayload(const QString &videoId, const QString &visitorData) {
    QJsonObject client;
    client.insert("clientName", "VISIONOS");
    client.insert("clientVersion", "1.02");
    client.insert("deviceMake", "Apple");
    client.insert("deviceModel", "RealityDevice17,1");
    client.insert("userAgent", QString::fromLatin1(kVisionOsUserAgent));
    client.insert("osName", "visionOS");
    client.insert("osVersion", "26.5.23O471");
    client.insert("hl", "en");
    if (!visitorData.isEmpty())
        client.insert("visitorData", visitorData);

    QJsonObject context;
    context.insert("client", client);

    QJsonObject root;
    root.insert("videoId", videoId);
    root.insert("context", context);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QByteArray InnerTube::buildBrowsePayload(const QString &browseId) {
    QJsonObject client;
    client.insert("clientName", "WEB");
    client.insert("clientVersion", "2.20250101.00.00");
    client.insert("hl", "en");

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

    QJsonObject context;
    context.insert("client", client);

    QJsonObject root;
    root.insert("query", query);
    root.insert("context", context);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

namespace {
bool protectedTrack(const QJsonObject &track) {
    return !track.value("drmFamilies").toArray().isEmpty()
        || !track.value("drmTrackType").toString().isEmpty();
}

// YouTube names the quality of portrait videos after their short dimension.
int qualityHeight(int width, int height) {
    return width > 0 ? qMin(width, height) : height;
}

bool listedHeight(int h) {
    return h == 1080 || h == 720 || h == 480 || h == 360;
}

struct TrackRank {
    int height = 0;
    bool avc = false;
    double fps = 0;
    int bitrate = 0;

    bool standardRate() const { return fps > 0 && fps <= 30; }

    bool betterThan(const TrackRank &best, int limit, bool tvAuto) const {
        if (!best.height) return true;
        // For HLS retain the lowest fallback only while every variant is
        // above the target. Rank equal-height fallbacks by codec as usual.
        if (height != best.height && qMax(height, best.height) > limit) return height < best.height;
        if (tvAuto && avc != best.avc && qMin(height, best.height) >= 480) return avc;
        if (height != best.height) return height > best.height;
        if (avc != best.avc) return avc;
        // Limit work on the A8 when a same-quality 24–30 fps track exists.
        // Explicit quality and desktop selections keep the higher bitrate.
        if (tvAuto && standardRate() != best.standardRate()) return standardRate();
        return bitrate > best.bitrate;
    }
};
} // namespace

ResolvedStream InnerTube::parsePlayerJson(const QByteArray &json, int maxHeight, bool preferAvc) {
    ResolvedStream out;
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isObject()) {
        out.error = QStringLiteral("Invalid player response");
        return out;
    }

    const QJsonObject root = doc.object();
    const QJsonObject status = root.value("playabilityStatus").toObject();
    if (status.value("status").toString() != "OK") {
        out.refused = !status.value("status").toString().isEmpty();
        out.error = status.value("reason").toString(status.value("status").toString());
        return out;
    }

    const QJsonObject sd = root.value("streamingData").toObject();
    const auto lifetime = sd.value("expiresInSeconds");
    if (!lifetime.isUndefined()) {
        const int seconds = lifetime.isString() ? lifetime.toString().toInt() : lifetime.toInt();
        out.expiresInSeconds = qMax(0, seconds);
    }
    out.hlsUrl = trackUrl(sd.value("hlsManifestUrl").toString());

    // Extract English (or first available) WebVTT caption track if present.
    const QJsonArray capTracks = root.value("captions").toObject()
                                     .value("playerCaptionsTracklistRenderer").toObject()
                                     .value("captionTracks").toArray();
    for (const QJsonValue &cv : capTracks) {
        const QJsonObject cap = cv.toObject();
        const QString base = trackUrl(cap.value("baseUrl").toString());
        const QString lang = cap.value("languageCode").toString();
        if (base.isEmpty())
            continue;
        if (out.captionUrl.isEmpty() || lang.startsWith("en")) {
            out.captionUrl = captionTrack(base);
            if (lang.startsWith("en"))
                break;
        }
    }

    const auto adaptive = sd.value("adaptiveFormats").toArray();
    int bestAudioBitrate = -1;
    bool audioAdvertised = false;
    bool hasDefaultAudio = false;
    QString audio;
    for (const auto &entry : adaptive) {
        const auto track = entry.toObject();
        if (!track.value("mimeType").toString().startsWith("audio/")) continue;
        audioAdvertised = true;
        if (protectedTrack(track)) continue;
        const int bitrate = track.value("bitrate").toInt();
        const bool isDefault = track.value("audioTrack").toObject().value("audioIsDefault").toBool();
        if (hasDefaultAudio && !isDefault) continue;
        if (isDefault == hasDefaultAudio && bitrate <= bestAudioBitrate) continue;
        const auto url = trackUrl(track.value("url").toString());
        if (url.isEmpty()) continue;
        audio = url;
        hasDefaultAudio = isDefault;
        bestAudioBitrate = bitrate;
    }

    TrackRank best;
    QSet<int> heights;
    auto consider = [&](const QJsonObject &track, bool separateAudio) {
        const int height = qualityHeight(track.value("width").toInt(), track.value("height").toInt());
        if (height <= 0) return;
        const bool newQuality = listedHeight(height) && !heights.contains(height);
        if (!newQuality && height > maxHeight) return;
        const auto mime = track.value("mimeType").toString();
        if ((separateAudio || !mime.isEmpty()) && !mime.startsWith("video/")) return;
        const TrackRank candidate{height, mime.contains("avc1", Qt::CaseInsensitive),
                                  track.value("fps").toDouble(), track.value("bitrate").toInt()};
        const bool select = height <= maxHeight && candidate.betterThan(best, maxHeight, preferAvc);
        // Signed track URLs can be kilobytes long. Validate each track that
        // could be selected or shown in the quality menu, skip the rest.
        if ((!select && !newQuality) || protectedTrack(track)) return;
        const auto url = trackUrl(track.value("url").toString());
        if (url.isEmpty()) return;
        if (newQuality) heights.insert(height);
        if (!select) return;
        best = candidate;
        out.videoUrl = url;
        out.audioUrl = separateAudio ? audio : QString();
        out.selectedHeight = height;
    };

    // Include muxed formats in both selection and the quality menu. A broken
    // or cipher-only audio track must not turn a playable movie into silent
    // video. Truly silent uploads with no alternatives are still playable.
    for (const auto &entry : sd.value("formats").toArray())
        consider(entry.toObject(), false);
    if (!audio.isEmpty() || (!audioAdvertised && !out.ok())) {
        for (const auto &entry : adaptive)
            consider(entry.toObject(), true);
    } else if (!out.ok()) {
        out.error = QStringLiteral("No playable audio track");
    }
    out.availableHeights = heights.values();
    std::sort(out.availableHeights.begin(), out.availableHeights.end(), std::greater<int>());
    return out;
}

ResolvedStream InnerTube::parseHlsManifest(const QByteArray &m3u8, int maxHeight,
                                           const QString &captionUrl, const QUrl &base, bool preferAvc) {
    ResolvedStream out;
    out.captionUrl = captionUrl;

    const QString text = QString::fromUtf8(m3u8);
    const QStringList lines = text.split('\n');

    static const QRegularExpression resRe(QStringLiteral("RESOLUTION=(\\d+)x(\\d+)"));
    static const QRegularExpression bwRe(QStringLiteral("[:,]BANDWIDTH=(\\d+)"));
    static const QRegularExpression fpsRe(QStringLiteral("[:,]FRAME-RATE=(\\d+(?:\\.\\d+)?)"));
    static const QRegularExpression codecsRe(QStringLiteral("CODECS=\"([^\"]+)\""));
    static const QRegularExpression audioGrpRe(QStringLiteral("AUDIO=\"([^\"]+)\""));
    static const QRegularExpression groupIdRe(QStringLiteral("GROUP-ID=\"([^\"]+)\""));
    static const QRegularExpression uriRe(QStringLiteral("URI=\"([^\"]+)\""));

    // Match each variant with a playable audio rendition first. An omitted
    // URI means in-band audio. A declared but unusable URI does not.
    struct AudioRendition { int priority; QString url; };
    QHash<QString, AudioRendition> audioGroups;
    for (const auto &rawLine : lines) {
        const auto line = rawLine.trimmed();
        if (!line.startsWith("#EXT-X-MEDIA:") || !line.contains("TYPE=AUDIO")) continue;
        const auto group = groupIdRe.match(line).captured(1);
        if (group.isEmpty()) continue;
        const auto path = uriRe.match(line).captured(1);
        const auto audio = trackUrl(path, base);
        if (line.contains("URI=") && audio.isEmpty()) continue;
        const int rank = line.contains("DEFAULT=YES") ? 2 : line.contains("LANGUAGE=\"en") ? 1 : 0;
        const auto existing = audioGroups.constFind(group);
        if (existing == audioGroups.cend() || existing->priority < rank)
            audioGroups.insert(group, {rank, audio});
    }

    TrackRank best;
    QSet<int> heights;
    // Some masters start at 720p. Allow that fallback for lower targets,
    // but never escalate a 720p player to a 1080p or 4K decode on its own.
    const int fallbackLimit = qMax(maxHeight, 720);
    for (int i = 0; i + 1 < lines.size(); ++i) {
        const QString line = lines[i].trimmed();
        if (!line.startsWith("#EXT-X-STREAM-INF:")) continue;
        const QString path = lines[i + 1].trimmed();
        if (path.isEmpty() || path.startsWith('#')) continue;
        const auto resolution = resRe.match(line);
        const int h = qualityHeight(resolution.captured(1).toInt(), resolution.captured(2).toInt());
        if (h <= 0) continue;
        const auto url = trackUrl(path, base);
        if (url.isEmpty()) continue;
        const auto group = audioGrpRe.match(line).captured(1);
        if (!group.isEmpty() && !audioGroups.contains(group)) continue;
        if (listedHeight(h)) heights.insert(h);
        if (h > fallbackLimit) continue;

        const TrackRank candidate{h, codecsRe.match(line).captured(1).contains("avc1", Qt::CaseInsensitive),
                                  fpsRe.match(line).captured(1).toDouble(), bwRe.match(line).captured(1).toInt()};
        if (!candidate.betterThan(best, maxHeight, preferAvc)) continue;
        best = candidate;
        out.videoUrl = url;
        out.selectedHeight = h;
        out.audioUrl = group.isEmpty() ? QString() : audioGroups.value(group).url;
    }
    out.availableHeights = heights.values();
    std::sort(out.availableHeights.begin(), out.availableHeights.end(), std::greater<int>());
    if (out.videoUrl.isEmpty())
        out.error = QStringLiteral("No playable HLS variants found");
    return out;
}

QVariantList InnerTube::parseBrowseJson(const QByteArray &json, int limit) {
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isObject())
        return {};
    QVariantList out;
    QSet<QString> seen;
    collectVideoRenderers(doc.object(), out, seen, limit);
    return out;
}
