#include "backend.h"
#include "innertube.h"

#include <QColor>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTextStream>
#include <QUrl>
#include <QUrlQuery>
#include <QVariantMap>

namespace {

int readTotalRamMb() {
    QFile f("/proc/meminfo");
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return 0;
    QTextStream in(&f);
    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (line.startsWith("MemTotal:")) {
            const QStringList parts = line.simplified().split(' ');
            if (parts.size() >= 2)
                return parts[1].toInt() / 1024;
        }
    }
    return 0;
}

QString formatViews(double views) {
    if (views <= 0.0)
        return {};
    if (views >= 1e9)
        return QString("%1B views").arg(views / 1e9, 0, 'f', 1);
    if (views >= 1e6)
        return QString("%1M views").arg(views / 1e6, 0, 'f', 1);
    if (views >= 1e3)
        return QString("%1K views").arg(views / 1e3, 0, 'f', 0);
    return QString("%1 views").arg(static_cast<long long>(views));
}

QString formatDurationSec(double sec, const QString &zeroLabel = QStringLiteral("0:00")) {
    if (sec <= 0.0)
        return zeroLabel;
    const int total = static_cast<int>(sec);
    const int h = total / 3600;
    const int m = (total % 3600) / 60;
    const int s = total % 60;
    if (h > 0)
        return QString("%1:%2:%3").arg(h).arg(m, 2, 10, QChar('0')).arg(s, 2, 10, QChar('0'));
    return QString("%1:%2").arg(m).arg(s, 2, 10, QChar('0'));
}

QString readTrimmedTextFile(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QByteArray raw = f.read(256);
    raw.replace('\0', ' ');
    return QString::fromUtf8(raw).simplified();
}

} // namespace

QString Backend::classifyFormFactor(const QString &deviceModel, int chassisType,
                                    const QString &makaseMode, bool siriRemote) {
    const QString overrideFf = qEnvironmentVariable("STREAMHUB_FORM_FACTOR").trimmed().toLower();
    if (overrideFf == "tv" || overrideFf == "tablet" || overrideFf == "phone" || overrideFf == "desktop")
        return overrideFf;

    const QString m = deviceModel.toLower();
    if (makaseMode == QStringLiteral("tv") || siriRemote
        || m.contains("apple tv") || m.contains("appletv")
        || m.contains("j42d") || m.contains("j105") || m.contains("j305") || m.contains("j255")) {
        return QStringLiteral("tv");
    }
    if (m.contains("iphone") || m.contains("pinephone") || m.contains("librem 5")
        || m.contains("fairphone") || m.contains("oneplus") || m.contains("pixel")
        || chassisType == 11) {
        return QStringLiteral("phone");
    }
    if (m.contains("ipad") || chassisType == 30 || chassisType == 31 || chassisType == 32) {
        return QStringLiteral("tablet");
    }
    return QStringLiteral("desktop");
}

Backend::Backend(QObject *parent, const QString &historyPath)
    : QObject(parent),
      m_nam(new QNetworkAccessManager(this)),
      m_historyPath(historyPath.isEmpty()
                        ? QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                              + "/stream/history.json"
                        : historyPath),
      m_servicesPath(historyPath.isEmpty()
                         ? QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
                               + "/stream/services.json"
                         : QFileInfo(historyPath).dir().filePath("services.json")),
      m_feedCachePath(historyPath.isEmpty()
                          ? QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                                + "/feeds.json"
                          : QFileInfo(historyPath).dir().filePath("feeds.json")) {
    // One-time seamless migration from legacy omarchy-streaming config/data paths.
    if (historyPath.isEmpty()) {
        const QString legacyCfg = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
                                  + "/omarchy-streaming/services.json";
        if (!QFileInfo::exists(m_servicesPath) && QFileInfo::exists(legacyCfg)) {
            QDir().mkpath(QFileInfo(m_servicesPath).absolutePath());
            QFile::copy(legacyCfg, m_servicesPath);
        }
        const QString legacyHist = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                                   + "/omarchy-streaming/history.json";
        if (!QFileInfo::exists(m_historyPath) && QFileInfo::exists(legacyHist)) {
            QDir().mkpath(QFileInfo(m_historyPath).absolutePath());
            QFile::copy(legacyHist, m_historyPath);
        }
        // Detect current Makase mode if present.
        QFile mf(QDir::homePath() + "/.local/state/makase/current-mode");
        if (mf.open(QIODevice::ReadOnly | QIODevice::Text))
            m_makaseMode = QString::fromUtf8(mf.readAll()).trimmed();
    }
    const QString arch = QSysInfo::currentCpuArchitecture();
    const int ram = readTotalRamMb();
    const bool lowRam = (ram > 0 && ram <= 2500);
    const bool lowRamArm = (arch == "arm64" && lowRam);

    m_siriRemoteConnected = detectSiriRemote();
    m_deviceModel = readTrimmedTextFile(QStringLiteral("/proc/device-tree/model"));
    if (m_deviceModel.isEmpty())
        m_deviceModel = readTrimmedTextFile(QStringLiteral("/sys/class/dmi/id/product_name"));
    const int chassisType = readTrimmedTextFile(QStringLiteral("/sys/class/dmi/id/chassis_type")).toInt();
    m_formFactor = classifyFormFactor(m_deviceModel, chassisType, m_makaseMode, m_siriRemoteConnected);

    m_maxHeight = (lowRamArm || m_formFactor == "phone") ? 720 : 1080;
#ifdef OMARCHY_HAS_WEBENGINE
    m_webEngineAvailable = !lowRamArm;
#else
    m_webEngineAvailable = false;
#endif
    const QString webBackend = m_webEngineAvailable
                                   ? QStringLiteral("WebEngine")
                                   : (!QStandardPaths::findExecutable("streamhub-wpe").isEmpty()
                                          || QFileInfo::exists(QCoreApplication::applicationDirPath() + "/streamhub-wpe")
                                          ? QStringLiteral("WPE")
                                          : QStringLiteral("External"));
    const QString shortModel = m_deviceModel.isEmpty() ? arch : m_deviceModel;
    m_hwLabel = QString("%1 · %2 · %3p · %4").arg(shortModel, m_formFactor).arg(m_maxHeight).arg(webBackend);

    auto addService = [&](const QString &id, const QString &name, const QString &icon,
                          const QString &badge, const QString &color, const QString &url,
                          bool native, bool enabled) {
        QVariantMap s;
        s.insert("id", id);
        s.insert("name", name);
        s.insert("icon", icon);
        s.insert("badge", badge);
        s.insert("color", color);
        s.insert("url", url);
        s.insert("native", native);
        s.insert("enabled", enabled);
        s.insert("custom", false);
        m_allServices.append(s);
    };
    addService("youtube", "YouTube", "qrc:/icons/youtube.svg", "▶", "#FF0000", "https://www.youtube.com", true, true);
    addService("netflix", "Netflix", "qrc:/icons/netflix.svg", "N", "#E50914", "https://www.netflix.com", false, true);
    addService("prime", "Prime Video", "qrc:/icons/prime.svg", "P", "#00A8E1", "https://www.primevideo.com", false, true);
    addService("disney", "Disney+", "qrc:/icons/disney.svg", "D+", "#29A9FF", "https://www.disneyplus.com", false, true);
    addService("max", "Max", "qrc:/icons/max.svg", "M", "#4A7BFF", "https://play.max.com", false, true);
    addService("iplayer", "BBC iPlayer", "qrc:/icons/iplayer.svg", "iP", "#FF4C98", "https://www.bbc.co.uk/iplayer", false, true);
    addService("appletv", "Apple TV+", "", "tv+", "#A1A1AA", "https://tv.apple.com", false, false);
    addService("twitch", "Twitch", "", "Tw", "#9146FF", "https://www.twitch.tv", false, false);
    addService("paramount", "Paramount+", "", "P+", "#0064FF", "https://www.paramountplus.com", false, false);
    addService("itvx", "ITVX", "", "ITV", "#D6FF00", "https://www.itv.com", false, false);
    addService("plex", "Plex", "", "Px", "#E5A00D", "https://app.plex.tv", false, false);
    addService("jellyfin", "Jellyfin", "", "JF", "#00A4DC", "http://localhost:8096", false, false);

    loadServices();
    if (!m_cookieBrowserExplicit && historyPath.isEmpty()) {
        const QString cfg = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
        if (QDir(cfg + "/chromium").exists())
            m_cookieBrowser = QStringLiteral("chromium+gnomekeyring");
        else if (QDir(cfg + "/google-chrome").exists())
            m_cookieBrowser = QStringLiteral("chrome+gnomekeyring");
    }
    rebuildEnabledServices();

    m_statusMessage = tr("Press / to search YouTube or pick an app below");
    loadHistory();
    loadFeedCache();

    // Pre-warm TLS and YouTube visitorData so the first play skips handshake + token fetch.
    if (historyPath.isEmpty()) {
        m_nam->connectToHostEncrypted(QStringLiteral("www.youtube.com"), 443);
        ensureVisitorData({});
    }

    // Pre-populate frame 1 immediately from disk cache on real app launch.
    if (historyPath.isEmpty()) {
        const QString initialCat = m_cookieBrowser.isEmpty() ? QStringLiteral("Trending") : QStringLiteral("Home");
        const QString cacheKey = initialCat + (m_cookieBrowser.isEmpty() ? "" : (":" + m_cookieBrowser));
        if (m_feedCache.contains(cacheKey) && !m_feedCache.value(cacheKey).isEmpty()) {
            m_activeCategory = initialCat;
            m_results = m_feedCache.value(cacheKey);
        }
    }
}

Backend::~Backend() {
    if (m_searchReply) {
        m_searchReply->disconnect(this);
        m_searchReply->abort();
        m_searchReply->deleteLater();
    }
    if (m_resolveReply) {
        m_resolveReply->disconnect(this);
        m_resolveReply->abort();
        m_resolveReply->deleteLater();
    }
    if (m_preResolveReply) {
        m_preResolveReply->disconnect(this);
        m_preResolveReply->abort();
        m_preResolveReply->deleteLater();
    }
    if (m_sponsorReply) {
        m_sponsorReply->disconnect(this);
        m_sponsorReply->abort();
        m_sponsorReply->deleteLater();
    }
}

void Backend::setStatus(const QString &msg) {
    if (m_statusMessage == msg)
        return;
    m_statusMessage = msg;
    emit statusMessageChanged();
}

bool Backend::detectSiriRemote() const {
    QDir hidraw("/sys/class/hidraw");
    for (const QString &entry : hidraw.entryList(QStringList{"hidraw*"}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        QFile f(hidraw.filePath(entry + "/device/uevent"));
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        const QString text = QString::fromLatin1(f.readAll()).toUpper();
        if (text.contains("026D") && (text.contains("004C") || text.contains("05AC")))
            return true;
    }
    return false;
}

void Backend::setCookieBrowser(const QString &spec) {
    const QString clean = spec.trimmed();
    m_cookieBrowserExplicit = true;
    if (m_cookieBrowser == clean)
        return;
    m_cookieBrowser = clean;
    m_authLoaded = false;
    m_youtubeAuth = {};
    emit cookieBrowserChanged();
    saveServices();
}

const YouTubeAuth &Backend::ensureYouTubeAuth() {
    if (!m_authLoaded) {
        m_authLoaded = true;
        m_youtubeAuth = CookieReader::readYouTubeAuth(m_cookieBrowser);
    }
    return m_youtubeAuth;
}

void Backend::loadFeedCache() {
    QFile f(m_feedCachePath);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject())
        return;
    const QJsonObject obj = doc.object();
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        if (!it.value().isArray())
            continue;
        QVariantList list;
        for (const QJsonValue &v : it.value().toArray())
            if (v.isObject())
                list.append(v.toObject().toVariantMap());
        if (!list.isEmpty())
            m_feedCache.insert(it.key(), list);
    }
}

void Backend::saveFeedCache() const {
    if (m_feedCachePath.isEmpty())
        return;
    QDir().mkpath(QFileInfo(m_feedCachePath).absolutePath());
    QJsonObject obj;
    for (auto it = m_feedCache.cbegin(); it != m_feedCache.cend(); ++it) {
        QJsonArray arr;
        for (const QVariant &v : it.value())
            arr.append(QJsonObject::fromVariantMap(v.toMap()));
        obj.insert(it.key(), arr);
    }
    QFile f(m_feedCachePath);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

void Backend::startFastSearch(const QString &query, const QString &cacheKey) {
    if (m_searchReply) {
        m_searchReply->disconnect(this);
        m_searchReply->abort();
        m_searchReply->deleteLater();
        m_searchReply = nullptr;
    }

    m_pendingQuery = query;
    m_pendingCacheKey = cacheKey;
    m_searching = true;
    emit searchingChanged();
    setStatus(tr("Loading %1...").arg(query));

    QNetworkRequest req(QUrl("https://www.youtube.com/youtubei/v1/search?prettyPrint=false"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("User-Agent",
                     "com.google.android.apps.youtube.vr.oculus/1.60.19 (Linux; U; Android 12L; eureka-user Build/SQ3A.220605.009.A1) gzip");
    req.setRawHeader("Accept-Language", "en-US,en;q=0.9");

    m_searchReply = m_nam->post(req, InnerTube::buildSearchPayload(query));
    connect(m_searchReply, &QNetworkReply::finished, this, [this, query] {
        QNetworkReply *reply = m_searchReply;
        m_searchReply = nullptr;
        m_searching = false;
        emit searchingChanged();
        if (!reply)
            return;
        const QByteArray body = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        reply->deleteLater();

        if (!ok) {
            setStatus(tr("YouTube search failed"));
            return;
        }
        const QVariantList list = InnerTube::parseBrowseJson(body, 20);
        if (list.isEmpty()) {
            setStatus(tr("No videos found for \"%1\"").arg(query));
            return;
        }
        m_results = list;
        if (!m_pendingCacheKey.isEmpty()) {
            m_feedCache.insert(m_pendingCacheKey, list);
            saveFeedCache();
        }
        emit resultsChanged();
        setStatus(tr("%Ln videos found", "", m_results.size()));
    });
}

void Backend::startBrowseFeed(const QString &browseId, const QString &label, const QString &cacheKey) {
    if (m_searchReply) {
        m_searchReply->disconnect(this);
        m_searchReply->abort();
        m_searchReply->deleteLater();
        m_searchReply = nullptr;
    }

    const YouTubeAuth &auth = ensureYouTubeAuth();
    if (!auth.valid()) {
        startFastSearch(QStringLiteral("trending videos this week"), cacheKey);
        return;
    }

    m_pendingQuery = label;
    m_pendingCacheKey = cacheKey;
    m_searching = true;
    emit searchingChanged();
    setStatus(tr("Loading %1...").arg(label));

    QNetworkRequest req(QUrl("https://www.youtube.com/youtubei/v1/browse?prettyPrint=false"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("User-Agent",
                     "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");
    req.setRawHeader("Origin", "https://www.youtube.com");
    req.setRawHeader("Referer", "https://www.youtube.com/");
    req.setRawHeader("Cookie", auth.cookieHeader.toUtf8());
    req.setRawHeader("Authorization", CookieReader::makeSapisidHash(auth.sapisid).toUtf8());
    req.setRawHeader("X-Origin", "https://www.youtube.com");

    m_searchReply = m_nam->post(req, InnerTube::buildBrowsePayload(browseId));
    connect(m_searchReply, &QNetworkReply::finished, this, [this, label] {
        QNetworkReply *reply = m_searchReply;
        m_searchReply = nullptr;
        m_searching = false;
        emit searchingChanged();
        if (!reply)
            return;
        const QByteArray body = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        reply->deleteLater();

        if (!ok) {
            setStatus(tr("YouTube search failed"));
            return;
        }
        const QVariantList list = InnerTube::parseBrowseJson(body, 20);
        if (list.isEmpty()) {
            setStatus(tr("No videos found for \"%1\"").arg(label));
            return;
        }
        m_results = list;
        if (!m_pendingCacheKey.isEmpty()) {
            m_feedCache.insert(m_pendingCacheKey, list);
            saveFeedCache();
        }
        emit resultsChanged();
        setStatus(tr("%Ln videos found", "", m_results.size()));
    });
}

void Backend::preResolveVideo(const QString &url) {
    const QString videoId = InnerTube::extractVideoId(url);
    if (videoId.isEmpty() || m_hlsCache.contains(videoId) || m_playerJsonCache.contains(videoId))
        return;
    if (m_visitorData.isEmpty())
        return;

    if (m_preResolveReply) {
        m_preResolveReply->disconnect(this);
        m_preResolveReply->abort();
        m_preResolveReply->deleteLater();
        m_preResolveReply = nullptr;
    }

    QNetworkRequest req(QUrl("https://www.youtube.com/youtubei/v1/player?prettyPrint=false"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("User-Agent", InnerTube::kVisionOsUserAgent);
    req.setRawHeader("X-Goog-Visitor-Id", m_visitorData.toUtf8());
    req.setRawHeader("X-YouTube-Client-Name", "101");
    req.setRawHeader("X-YouTube-Client-Version", "1.02");

    m_preResolveReply = m_nam->post(req, InnerTube::buildPlayerPayload(videoId, m_visitorData));
    connect(m_preResolveReply, &QNetworkReply::finished, this, [this, videoId] {
        QNetworkReply *reply = m_preResolveReply;
        m_preResolveReply = nullptr;
        if (!reply)
            return;
        const QByteArray body = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        reply->deleteLater();
        if (!ok || body.isEmpty())
            return;
        m_playerJsonCache.insert(videoId, body);
        m_playerCacheOrder.removeAll(videoId);
        m_playerCacheOrder.append(videoId);
        while (m_playerCacheOrder.size() > 6) {
            const QString evicted = m_playerCacheOrder.takeFirst();
            m_playerJsonCache.remove(evicted);
            m_hlsCache.remove(evicted);
            m_captionCache.remove(evicted);
        }
    });
}

void Backend::setStreamError(const QString &err) {
    if (m_streamError == err)
        return;
    m_streamError = err;
    emit streamErrorChanged();
}

void Backend::setResolvingStream(bool resolving) {
    if (m_resolvingStream == resolving)
        return;
    m_resolvingStream = resolving;
    emit resolvingStreamChanged();
}

void Backend::ensureVisitorData(std::function<void()> onReady) {
    if (!m_visitorData.isEmpty()) {
        if (onReady)
            onReady();
        return;
    }
    if (onReady)
        m_visitorWaiters.append(std::move(onReady));
    if (m_visitorReply)
        return;

    QNetworkRequest req(QUrl("https://www.youtube.com/sw.js_data"));
    req.setRawHeader("User-Agent", InnerTube::kVisionOsUserAgent);
    m_visitorReply = m_nam->get(req);
    connect(m_visitorReply, &QNetworkReply::finished, this, [this] {
        QNetworkReply *reply = m_visitorReply;
        m_visitorReply = nullptr;
        if (reply) {
            if (reply->error() == QNetworkReply::NoError) {
                const QString vd = InnerTube::extractVisitorData(reply->readAll());
                if (!vd.isEmpty())
                    m_visitorData = vd;
            }
            reply->deleteLater();
        }
        auto waiters = std::move(m_visitorWaiters);
        m_visitorWaiters.clear();
        for (auto &fn : waiters) {
            if (fn)
                fn();
        }
    });
}

void Backend::applyResolvedHls(const QString &videoId, const QByteArray &m3u8,
                               const QString &captionUrl) {
    const int targetH = m_preferredQuality > 0 ? m_preferredQuality : m_maxHeight;
    const ResolvedStream stream = InnerTube::parseHlsManifest(m3u8, targetH, captionUrl);
    setResolvingStream(false);
    if (!stream.ok()) {
        const QString err = stream.error.isEmpty() ? tr("Could not parse video stream") : stream.error;
        setStreamError(err);
        setStatus(err);
        return;
    }
    m_hlsCache.insert(videoId, m3u8);
    if (!captionUrl.isEmpty())
        m_captionCache.insert(videoId, captionUrl);
    m_playerCacheOrder.removeAll(videoId);
    m_playerCacheOrder.append(videoId);
    while (m_playerCacheOrder.size() > 6) {
        const QString evicted = m_playerCacheOrder.takeFirst();
        m_playerJsonCache.remove(evicted);
        m_hlsCache.remove(evicted);
        m_captionCache.remove(evicted);
    }

    setStreamError({});
    m_currentVideoStreamUrl = stream.videoUrl;
    m_currentAudioStreamUrl = stream.audioUrl;
    m_currentCaptionUrl = stream.captionUrl;
    m_currentQuality = stream.selectedHeight > 0 ? stream.selectedHeight : targetH;
    m_availableQualities.clear();
    for (int h : stream.availableHeights)
        m_availableQualities.append(h);
    emit streamReady(m_currentVideoStreamUrl, m_currentAudioStreamUrl, m_currentCaptionUrl);
}

void Backend::fetchHlsManifest(const QString &url, const QString &videoId,
                               const QString &hlsUrl, const QString &captionUrl) {
    if (m_hlsReply) {
        m_hlsReply->disconnect(this);
        m_hlsReply->abort();
        m_hlsReply->deleteLater();
        m_hlsReply = nullptr;
    }

    QNetworkRequest req{QUrl(hlsUrl)};
    req.setRawHeader("User-Agent", InnerTube::kVisionOsUserAgent);
    m_hlsReply = m_nam->get(req);
    connect(m_hlsReply, &QNetworkReply::finished, this, [this, url, videoId, captionUrl] {
        QNetworkReply *reply = m_hlsReply;
        m_hlsReply = nullptr;
        if (!reply)
            return;
        const QByteArray body = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        const QString netErr = reply->errorString();
        reply->deleteLater();

        if (!m_playing || m_currentUrl != url)
            return;

        if (!ok || body.isEmpty()) {
            setResolvingStream(false);
            const QString err = tr("Could not load video stream (%1)").arg(netErr);
            setStreamError(err);
            setStatus(err);
            return;
        }
        applyResolvedHls(videoId, body, captionUrl);
    });
}

void Backend::applyResolvedPlayerJson(const QString &url, const QString &videoId,
                                      const QByteArray &json) {
    const int targetH = m_preferredQuality > 0 ? m_preferredQuality : m_maxHeight;
    const ResolvedStream stream = InnerTube::parsePlayerJson(json, targetH);
    if (!stream.ok()) {
        setResolvingStream(false);
        const QString err = !stream.error.isEmpty() ? stream.error : tr("Video unavailable");
        setStreamError(err);
        setStatus(err);
        return;
    }

    // Prefer single-variant HLS playlist parsing so libmpv opens 1 video + 1 audio
    // stream immediately instead of probing all 30+ master HLS variants.
    if (stream.videoUrl.isEmpty() && !stream.hlsUrl.isEmpty()) {
        fetchHlsManifest(url, videoId, stream.hlsUrl, stream.captionUrl);
        return;
    }

    setResolvingStream(false);
    setStreamError({});
    m_currentVideoStreamUrl = stream.videoUrl;
    m_currentAudioStreamUrl = stream.audioUrl;
    m_currentCaptionUrl = stream.captionUrl;
    m_currentQuality = stream.selectedHeight > 0 ? stream.selectedHeight : targetH;
    m_availableQualities.clear();
    for (int h : stream.availableHeights)
        m_availableQualities.append(h);
    emit streamReady(m_currentVideoStreamUrl, m_currentAudioStreamUrl, m_currentCaptionUrl);
}

void Backend::fetchSponsorSegments(const QString &videoId) {
    if (m_sponsorReply) {
        m_sponsorReply->disconnect(this);
        m_sponsorReply->abort();
        m_sponsorReply->deleteLater();
        m_sponsorReply = nullptr;
    }
    m_sponsorSegments.clear();
    emit sponsorSegmentsChanged();

    if (!m_sponsorBlockEnabled || videoId.isEmpty())
        return;

    QUrl url("https://sponsor.ajay.app/api/skipSegments");
    QUrlQuery q;
    q.addQueryItem("videoID", videoId);
    q.addQueryItem("categories", "[\"sponsor\",\"selfpromo\"]");
    url.setQuery(q);

    m_sponsorReply = m_nam->get(QNetworkRequest(url));
    connect(m_sponsorReply, &QNetworkReply::finished, this, [this, videoId] {
        QNetworkReply *reply = m_sponsorReply;
        m_sponsorReply = nullptr;
        if (!reply)
            return;
        const QByteArray body = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        reply->deleteLater();
        if (!ok || InnerTube::extractVideoId(m_currentUrl) != videoId)
            return;

        const QJsonDocument doc = QJsonDocument::fromJson(body);
        if (!doc.isArray())
            return;
        QVariantList segs;
        for (const QJsonValue &v : doc.array()) {
            const QJsonObject obj = v.toObject();
            const QJsonArray seg = obj.value("segment").toArray();
            if (seg.size() == 2) {
                QVariantMap m;
                m.insert("start", seg[0].toDouble());
                m.insert("end", seg[1].toDouble());
                m.insert("category", obj.value("category").toString("sponsor"));
                segs.append(m);
            }
        }
        m_sponsorSegments = segs;
        emit sponsorSegmentsChanged();
    });
}

void Backend::setPreferredQuality(int height, double currentPosition) {
    if (m_preferredQuality == height)
        return;
    m_preferredQuality = height;
    emit preferredQualityChanged();

    if (m_playing && !m_currentUrl.isEmpty()) {
        const QString videoId = InnerTube::extractVideoId(m_currentUrl);
        if (!videoId.isEmpty()) {
            if (currentPosition > 3.0) {
                m_currentResumePosition = currentPosition;
                emit currentVideoChanged();
            }
            if (m_hlsCache.contains(videoId)) {
                applyResolvedHls(videoId, m_hlsCache.value(videoId), m_captionCache.value(videoId));
            } else if (m_playerJsonCache.contains(videoId)) {
                applyResolvedPlayerJson(m_currentUrl, videoId, m_playerJsonCache.value(videoId));
            }
        }
    }
}

void Backend::setSponsorBlockEnabled(bool on) {
    if (m_sponsorBlockEnabled == on)
        return;
    m_sponsorBlockEnabled = on;
    emit sponsorBlockChanged();
    saveServices();
}

void Backend::launchBluetoothSettings() {
    for (const char *cmd : {"omarchy-launch-bluetooth", "blueberry", "blueman-manager"}) {
        const QString exe = QStandardPaths::findExecutable(cmd);
        if (!exe.isEmpty()) {
            QProcess::startDetached(exe, {});
            return;
        }
    }
}

void Backend::retryCurrentVideo() {
    if (!m_playing || m_currentUrl.isEmpty())
        return;
    const QString videoId = InnerTube::extractVideoId(m_currentUrl);
    if (!videoId.isEmpty()) {
        m_playerJsonCache.remove(videoId);
        m_hlsCache.remove(videoId);
    }
    m_visitorData.clear();
    resolveCurrentVideoStream(m_currentUrl);
}

void Backend::fetchPlayerForVideo(const QString &url, const QString &videoId) {
    if (!m_playing || m_currentUrl != url)
        return;

    QNetworkRequest req(QUrl("https://www.youtube.com/youtubei/v1/player?prettyPrint=false"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("User-Agent", InnerTube::kVisionOsUserAgent);
    if (!m_visitorData.isEmpty())
        req.setRawHeader("X-Goog-Visitor-Id", m_visitorData.toUtf8());
    req.setRawHeader("X-YouTube-Client-Name", "101");
    req.setRawHeader("X-YouTube-Client-Version", "1.02");

    m_resolveReply = m_nam->post(req, InnerTube::buildPlayerPayload(videoId, m_visitorData));
    connect(m_resolveReply, &QNetworkReply::finished, this, [this, url, videoId] {
        QNetworkReply *reply = m_resolveReply;
        m_resolveReply = nullptr;
        if (!reply)
            return;
        const QByteArray body = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        const QString netErr = reply->errorString();
        reply->deleteLater();

        if (!m_playing || m_currentUrl != url)
            return;

        if (ok && !body.isEmpty()) {
            m_playerJsonCache.insert(videoId, body);
            m_playerCacheOrder.removeAll(videoId);
            m_playerCacheOrder.append(videoId);
            while (m_playerCacheOrder.size() > 6) {
                const QString evicted = m_playerCacheOrder.takeFirst();
                m_playerJsonCache.remove(evicted);
                m_hlsCache.remove(evicted);
                m_captionCache.remove(evicted);
            }
            applyResolvedPlayerJson(url, videoId, body);
            return;
        }
        setResolvingStream(false);
        const QString err = tr("Could not connect to YouTube (%1)").arg(netErr);
        setStreamError(err);
        setStatus(err);
    });
}

void Backend::resolveCurrentVideoStream(const QString &url) {
    if (m_resolveReply) {
        m_resolveReply->disconnect(this);
        m_resolveReply->abort();
        m_resolveReply->deleteLater();
        m_resolveReply = nullptr;
    }
    if (m_hlsReply) {
        m_hlsReply->disconnect(this);
        m_hlsReply->abort();
        m_hlsReply->deleteLater();
        m_hlsReply = nullptr;
    }

    m_currentVideoStreamUrl.clear();
    m_currentAudioStreamUrl.clear();
    m_currentCaptionUrl.clear();
    setStreamError({});
    setResolvingStream(true);

    const QString videoId = InnerTube::extractVideoId(url);
    if (videoId.isEmpty()) {
        setResolvingStream(false);
        m_currentVideoStreamUrl = url;
        emit streamReady(m_currentVideoStreamUrl, {}, {});
        return;
    }

    fetchSponsorSegments(videoId);

    // Instant 0ms start if HLS manifest or player JSON is already cached!
    if (m_hlsCache.contains(videoId)) {
        applyResolvedHls(videoId, m_hlsCache.value(videoId), m_captionCache.value(videoId));
        return;
    }
    if (m_playerJsonCache.contains(videoId)) {
        applyResolvedPlayerJson(url, videoId, m_playerJsonCache.value(videoId));
        return;
    }

    ensureVisitorData([this, url, videoId] {
        fetchPlayerForVideo(url, videoId);
    });
}

void Backend::searchYouTube(const QString &query) {
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty())
        return;
    startFastSearch(trimmed);
}

void Backend::loadCategory(const QString &category) {
    const QString cat = category.trimmed();
    if (cat.isEmpty())
        return;
    if (m_activeCategory != cat) {
        m_activeCategory = cat;
        emit activeCategoryChanged();
    }

    const QString cacheKey = cat + (m_cookieBrowser.isEmpty() ? "" : (":" + m_cookieBrowser));
    if (m_feedCache.contains(cacheKey) && !m_feedCache.value(cacheKey).isEmpty()) {
        m_results = m_feedCache.value(cacheKey);
        emit resultsChanged();
    }

    if (cat == "Home" && !m_cookieBrowser.isEmpty()) {
        startBrowseFeed(QStringLiteral("FEwhat_to_watch"), tr("Home"), cacheKey);
        return;
    }
    if (cat == "Subscriptions" && !m_cookieBrowser.isEmpty()) {
        startBrowseFeed(QStringLiteral("FEsubscriptions"), tr("Subscriptions"), cacheKey);
        return;
    }
    if (cat == "Watch Later" && !m_cookieBrowser.isEmpty()) {
        startBrowseFeed(QStringLiteral("VLWL"), tr("Watch Later"), cacheKey);
        return;
    }
    QString query = cat;
    if (cat == "Trending" || cat == "Home")
        query = "trending videos this week";
    else if (cat == "Tech")
        query = "linux hardware tech review 4k";
    else if (cat == "Music")
        query = "official music video 2025";
    else if (cat == "Gaming")
        query = "gaming trailers gameplay 4k";
    else if (cat == "News")
        query = "world news live highlights";
    else if (cat == "Science")
        query = "space science documentary 4k";
    startFastSearch(query, cacheKey);
}

bool Backend::parseYouTubeHtml(const QByteArray &html, const QString &query) {
    Q_UNUSED(query);
    const QByteArray marker = "var ytInitialData = ";
    qsizetype pos = html.indexOf(marker);
    if (pos < 0)
        return false;
    pos += marker.size();

    // Find the balanced JSON object end without stopping on semicolons inside strings.
    qsizetype end = -1;
    int depth = 0;
    bool inStr = false;
    bool esc = false;
    for (qsizetype i = pos; i < html.size(); ++i) {
        const char c = html[i];
        if (inStr) {
            if (esc) {
                esc = false;
            } else if (c == '\\') {
                esc = true;
            } else if (c == '"') {
                inStr = false;
            }
            continue;
        }
        if (c == '"') {
            inStr = true;
        } else if (c == '{') {
            ++depth;
        } else if (c == '}') {
            if (--depth == 0) {
                end = i + 1;
                break;
            }
        }
    }
    if (end <= pos)
        return false;

    const QJsonDocument doc = QJsonDocument::fromJson(html.mid(pos, end - pos));
    if (!doc.isObject())
        return false;

    auto readText = [](const QJsonObject &obj) -> QString {
        if (obj.contains("simpleText"))
            return obj.value("simpleText").toString();
        const QJsonArray runs = obj.value("runs").toArray();
        QString out;
        for (const QJsonValue &r : runs)
            out += r.toObject().value("text").toString();
        return out;
    };

    QVariantList list;
    const QJsonArray sections = doc.object()
                                    .value("contents").toObject()
                                    .value("twoColumnSearchResultsRenderer").toObject()
                                    .value("primaryContents").toObject()
                                    .value("sectionListRenderer").toObject()
                                    .value("contents").toArray();
    for (const QJsonValue &secVal : sections) {
        const QJsonArray items = secVal.toObject()
                                     .value("itemSectionRenderer").toObject()
                                     .value("contents").toArray();
        for (const QJsonValue &itVal : items) {
            const QJsonObject vr = itVal.toObject().value("videoRenderer").toObject();
            const QString id = vr.value("videoId").toString();
            if (id.isEmpty())
                continue;
            const QString title = readText(vr.value("title").toObject());
            QString channel = readText(vr.value("ownerText").toObject());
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
            item.insert("title", title.isEmpty() ? tr("Untitled") : title);
            item.insert("channel", channel);
            item.insert("duration", duration);
            item.insert("views", views);
            item.insert("thumbnail", QString("https://i.ytimg.com/vi/%1/hqdefault.jpg").arg(id));
            item.insert("url", QString("https://www.youtube.com/watch?v=%1").arg(id));
            list.append(item);
            if (list.size() >= 16)
                break;
        }
        if (list.size() >= 16)
            break;
    }

    if (list.isEmpty())
        return false;

    m_results = list;
    if (!m_pendingCacheKey.isEmpty()) {
        m_feedCache.insert(m_pendingCacheKey, list);
        saveFeedCache();
    }
    emit resultsChanged();
    setStatus(tr("%Ln videos found", "", m_results.size()));
    return true;
}

bool Backend::parseSearchJson(const QByteArray &json, const QString &query) {
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        setStatus(tr("Could not read search results"));
        return false;
    }

    QVariantList list;
    const QJsonArray entries = doc.object().value("entries").toArray();
    for (const QJsonValue &val : entries) {
        const QJsonObject obj = val.toObject();
        const QString id = obj.value("id").toString();
        QString url = obj.value("url").toString();
        if (url.isEmpty() && !id.isEmpty())
            url = QString("https://www.youtube.com/watch?v=%1").arg(id);
        if (url.isEmpty())
            continue;
        if (!url.startsWith("http"))
            url = QString("https://www.youtube.com/watch?v=%1").arg(url);

        QString channel = obj.value("channel").toString();
        if (channel.isEmpty())
            channel = obj.value("uploader").toString();

        QString duration = obj.value("duration_string").toString();
        if (duration.isEmpty())
            duration = formatDurationSec(obj.value("duration").toDouble(), QStringLiteral("LIVE"));

        QString thumbnail = obj.value("thumbnail").toString();
        if (thumbnail.isEmpty() && !id.isEmpty())
            thumbnail = QString("https://i.ytimg.com/vi/%1/hqdefault.jpg").arg(id);

        QVariantMap item;
        item.insert("id", id);
        item.insert("title", obj.value("title").toString(tr("Untitled")));
        item.insert("channel", channel);
        item.insert("duration", duration);
        item.insert("views", formatViews(obj.value("view_count").toDouble()));
        item.insert("thumbnail", thumbnail);
        item.insert("url", url);
        list.append(item);
    }

    m_results = list;
    if (!m_pendingCacheKey.isEmpty() && !list.isEmpty()) {
        m_feedCache.insert(m_pendingCacheKey, list);
        saveFeedCache();
    }
    emit resultsChanged();
    if (m_results.isEmpty()) {
        setStatus(tr("No videos found for \"%1\"").arg(query));
    } else {
        setStatus(tr("%Ln videos found", "", m_results.size()));
    }
    return true;
}

void Backend::loadHistory() {
    QFile f(m_historyPath);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isArray())
        return;
    QVariantList loaded;
    for (const QJsonValue &v : doc.array()) {
        if (v.isObject())
            loaded.append(v.toObject().toVariantMap());
    }
    m_history = loaded;
    emit historyChanged();
}

void Backend::saveHistory() const {
    if (m_historyPath.isEmpty())
        return;
    QDir().mkpath(QFileInfo(m_historyPath).absolutePath());
    QJsonArray arr;
    for (const QVariant &v : m_history)
        arr.append(QJsonObject::fromVariantMap(v.toMap()));
    QFile f(m_historyPath);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

void Backend::playVideo(const QString &url, const QString &title,
                        const QString &channel, const QString &thumbnail,
                        double resumeAt) {
    if (url.isEmpty())
        return;
    m_currentUrl = url;
    m_currentTitle = title;
    m_currentChannel = channel;
    m_currentThumbnail = thumbnail;
    m_currentResumePosition = resumeAt > 3.0 ? resumeAt : 0.0;

    // Move or insert at the front of Continue Watching history.
    QVariantMap entry;
    entry.insert("url", url);
    entry.insert("title", title);
    entry.insert("channel", channel);
    entry.insert("thumbnail", thumbnail);
    entry.insert("position", m_currentResumePosition);
    entry.insert("duration", 0.0);
    entry.insert("progress", 0.0);
    for (int i = 0; i < m_history.size(); ++i) {
        const QVariantMap existing = m_history.at(i).toMap();
        if (existing.value("url").toString() == url) {
            if (m_currentResumePosition <= 0.0)
                entry.insert("position", existing.value("position").toDouble());
            entry.insert("duration", existing.value("duration").toDouble());
            entry.insert("progress", existing.value("progress").toDouble());
            if (thumbnail.isEmpty())
                entry.insert("thumbnail", existing.value("thumbnail").toString());
            m_history.removeAt(i);
            break;
        }
    }
    m_history.prepend(entry);
    while (m_history.size() > 12)
        m_history.removeLast();
    emit historyChanged();
    saveHistory();

    emit currentVideoChanged();
    if (!m_playing) {
        m_playing = true;
        emit playingChanged();
    }
    setStatus(tr("Playing: %1").arg(title));
    resolveCurrentVideoStream(url);
}

void Backend::recordProgress(double position, double duration) {
    if (m_currentUrl.isEmpty() || duration <= 1.0 || m_history.isEmpty())
        return;
    QVariantMap top = m_history.first().toMap();
    if (top.value("url").toString() != m_currentUrl)
        return;
    const double clamped = qBound(0.0, position, duration);
    top.insert("position", clamped);
    top.insert("duration", duration);
    top.insert("progress", qBound(0.0, clamped / duration, 1.0));
    m_history[0] = top;
    emit historyChanged();
    saveHistory();
}

void Backend::stopPlayback() {
    if (!m_playing)
        return;
    if (m_resolveReply) {
        m_resolveReply->disconnect(this);
        m_resolveReply->abort();
        m_resolveReply->deleteLater();
        m_resolveReply = nullptr;
    }
    if (m_hlsReply) {
        m_hlsReply->disconnect(this);
        m_hlsReply->abort();
        m_hlsReply->deleteLater();
        m_hlsReply = nullptr;
    }
    setResolvingStream(false);
    setStreamError({});
    m_playing = false;
    m_currentUrl.clear();
    m_currentVideoStreamUrl.clear();
    m_currentAudioStreamUrl.clear();
    m_currentTitle.clear();
    m_currentChannel.clear();
    m_currentThumbnail.clear();
    m_currentResumePosition = 0.0;
    emit currentVideoChanged();
    emit playingChanged();
    setStatus(tr("Press / to search YouTube or pick an app below"));
}

void Backend::clearResults() {
    if (m_results.isEmpty())
        return;
    m_results.clear();
    emit resultsChanged();
    setStatus(tr("Press / to search YouTube or pick an app below"));
}

void Backend::launchWebApp(const QString &id, const QString &url) {
    // 1. Prefer lightweight native Wayland WPE WebKit (~180 MB RAM, zero browser chrome,
    //    ideal for 2 GB aarch64 devices like Apple TV HD / iPad mini 4).
    QString wpe = QCoreApplication::applicationDirPath() + "/streamhub-wpe";
    if (!QFileInfo::exists(wpe) || !QFileInfo(wpe).isExecutable())
        wpe = QStandardPaths::findExecutable("streamhub-wpe");
    if (!wpe.isEmpty()) {
        QStringList args;
        if (m_tvMode || QSysInfo::currentCpuArchitecture() == "arm64")
            args << "--fullscreen";
        args << "--title" << QString("StreamHub — %1").arg(id) << url;
        QProcess::startDetached(wpe, args);
        setStatus(tr("Launched %1").arg(id));
        return;
    }

    const QString cog = QStandardPaths::findExecutable("cog");
    if (!cog.isEmpty()) {
        QProcess::startDetached(cog, {"--platform=wl", "--bg-color=#000000", url});
        setStatus(tr("Launched %1").arg(id));
        return;
    }

    if (QSysInfo::currentCpuArchitecture() == "arm64" && id == "netflix") {
        const QString kodi = QStandardPaths::findExecutable("kodi");
        if (!kodi.isEmpty()) {
            QProcess::startDetached(kodi, {});
            setStatus(tr("Launching Kodi for Netflix (aarch64)"));
            return;
        }
    }

    QString browser;
    for (const char *cand : {"chromium", "google-chrome-stable", "brave", "vivaldi"}) {
        browser = QStandardPaths::findExecutable(cand);
        if (!browser.isEmpty())
            break;
    }
    if (!browser.isEmpty()) {
        const QString profileDir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                                   + "/omarchy-streaming/profiles/" + id;
        QDir().mkpath(profileDir);

        QStringList args = {
            QString("--app=%1").arg(url),
            QString("--user-data-dir=%1").arg(profileDir),
            QString("--class=omarchy-stream-%1").arg(id),
            "--ozone-platform-hint=auto",
            "--enable-features=VaapiVideoDecodeLinuxGL,UseOzonePlatform",
            "--no-first-run",
            "--no-default-browser-check",
        };
        if (m_tvMode || QSysInfo::currentCpuArchitecture() == "arm64") {
            args << "--kiosk"
                 << "--renderer-process-limit=1"
                 << "--js-flags=--max-old-space-size=256";
        }
        QProcess::startDetached(browser, args);
        setStatus(tr("Launched %1").arg(id));
        return;
    }

    const QString firefox = QStandardPaths::findExecutable("firefox");
    if (!firefox.isEmpty()) {
        QProcess::startDetached(firefox, {"--new-window", url});
        setStatus(tr("Launched %1").arg(id));
        return;
    }

    if (QDesktopServices::openUrl(QUrl(url))) {
        setStatus(tr("Launched %1").arg(id));
        return;
    }
    setStatus(tr("No browser is installed"));
}

void Backend::loadServices() {
    QFile f(m_servicesPath);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject())
        return;
    const QJsonObject root = doc.object();
    if (root.contains("youtube_cookies")) {
        m_cookieBrowser = root.value("youtube_cookies").toString();
        m_cookieBrowserExplicit = true;
    }
    if (root.contains("sponsorblock"))
        m_sponsorBlockEnabled = root.value("sponsorblock").toBool(true);
    const QJsonObject enabledObj = root.value("enabled").toObject();
    for (int i = 0; i < m_allServices.size(); ++i) {
        QVariantMap svc = m_allServices[i].toMap();
        const QString id = svc.value("id").toString();
        if (id != "youtube" && enabledObj.contains(id)) {
            svc.insert("enabled", enabledObj.value(id).toBool());
            m_allServices[i] = svc;
        }
    }
    for (const QJsonValue &v : root.value("custom").toArray()) {
        if (!v.isObject())
            continue;
        QVariantMap svc = v.toObject().toVariantMap();
        if (svc.value("id").toString().isEmpty() || svc.value("url").toString().isEmpty())
            continue;
        svc.insert("custom", true);
        svc.insert("native", false);
        if (!svc.contains("enabled"))
            svc.insert("enabled", true);
        m_allServices.append(svc);
    }
}

void Backend::saveServices() const {
    if (m_servicesPath.isEmpty())
        return;
    QDir().mkpath(QFileInfo(m_servicesPath).absolutePath());
    QJsonObject enabledObj;
    QJsonArray customArr;
    for (const QVariant &v : m_allServices) {
        const QVariantMap svc = v.toMap();
        if (svc.value("custom").toBool()) {
            customArr.append(QJsonObject::fromVariantMap(svc));
        } else {
            enabledObj.insert(svc.value("id").toString(), svc.value("enabled").toBool());
        }
    }
    QJsonObject root;
    root.insert("enabled", enabledObj);
    root.insert("custom", customArr);
    if (m_cookieBrowserExplicit || !m_cookieBrowser.isEmpty())
        root.insert("youtube_cookies", m_cookieBrowser);
    root.insert("sponsorblock", m_sponsorBlockEnabled);
    QFile f(m_servicesPath);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
}

void Backend::rebuildEnabledServices() {
    QVariantList enabled;
    for (const QVariant &v : m_allServices) {
        if (v.toMap().value("enabled").toBool())
            enabled.append(v);
    }
    m_services = enabled;
    emit servicesChanged();
}

void Backend::toggleService(const QString &id) {
    if (id == "youtube")
        return;
    for (int i = 0; i < m_allServices.size(); ++i) {
        QVariantMap svc = m_allServices[i].toMap();
        if (svc.value("id").toString() != id)
            continue;
        const bool next = !svc.value("enabled").toBool();
        svc.insert("enabled", next);
        m_allServices[i] = svc;
        if (!next && m_activeServiceId == id)
            closeWebService();
        saveServices();
        rebuildEnabledServices();
        return;
    }
}

bool Backend::addCustomService(const QString &name, const QString &url, const QString &color) {
    const QString cleanName = name.trimmed();
    QString cleanUrl = url.trimmed();
    if (cleanName.isEmpty() || cleanUrl.isEmpty())
        return false;
    if (!cleanUrl.startsWith("http://") && !cleanUrl.startsWith("https://"))
        cleanUrl.prepend("https://");

    QString id = cleanName.toLower();
    id.remove(QRegularExpression("[^a-z0-9]+"));
    if (id.isEmpty())
        id = "custom";
    QString uniqueId = "custom-" + id;
    int suffix = 2;
    auto exists = [&](const QString &cand) {
        for (const QVariant &v : m_allServices)
            if (v.toMap().value("id").toString() == cand)
                return true;
        return false;
    };
    while (exists(uniqueId))
        uniqueId = QString("custom-%1-%2").arg(id).arg(suffix++);

    QVariantMap svc;
    svc.insert("id", uniqueId);
    svc.insert("name", cleanName);
    svc.insert("icon", QString());
    svc.insert("badge", cleanName.left(2).toUpper());
    svc.insert("color", color.trimmed().isEmpty() ? QStringLiteral("#7aa2f7") : color.trimmed());
    svc.insert("url", cleanUrl);
    svc.insert("native", false);
    svc.insert("enabled", true);
    svc.insert("custom", true);
    m_allServices.append(svc);
    saveServices();
    rebuildEnabledServices();
    return true;
}

void Backend::removeCustomService(const QString &id) {
    for (int i = 0; i < m_allServices.size(); ++i) {
        const QVariantMap svc = m_allServices[i].toMap();
        if (svc.value("id").toString() == id && svc.value("custom").toBool()) {
            m_allServices.removeAt(i);
            if (m_activeServiceId == id)
                closeWebService();
            saveServices();
            rebuildEnabledServices();
            return;
        }
    }
}

void Backend::openService(const QString &id) {
    if (id == "youtube") {
        closeWebService();
        return;
    }
    for (const QVariant &v : m_allServices) {
        const QVariantMap svc = v.toMap();
        if (svc.value("id").toString() != id)
            continue;
        const QString name = svc.value("name").toString();
        const QString url = svc.value("url").toString();
        if (m_webEngineAvailable) {
            if (m_playing)
                stopPlayback();
            m_activeServiceId = id;
            m_activeServiceName = name;
            m_activeWebUrl = url;
            emit activeServiceChanged();
            setStatus(tr("Streaming %1").arg(name));
        } else {
            launchWebApp(id, url);
        }
        return;
    }
}

void Backend::openYouTubeWeb() {
    if (m_webEngineAvailable) {
        if (m_playing)
            stopPlayback();
        m_activeServiceId = QStringLiteral("youtube");
        m_activeServiceName = QStringLiteral("YouTube");
        m_activeWebUrl = QStringLiteral("https://www.youtube.com");
        emit activeServiceChanged();
        setStatus(tr("Streaming %1").arg(QStringLiteral("YouTube")));
    } else {
        launchWebApp("youtube", "https://www.youtube.com");
    }
}

void Backend::closeWebService() {
    if (m_activeServiceId == "youtube" && m_activeWebUrl.isEmpty())
        return;
    m_activeServiceId = QStringLiteral("youtube");
    m_activeServiceName = QStringLiteral("YouTube");
    m_activeWebUrl.clear();
    emit activeServiceChanged();
    setStatus(tr("Press / to search YouTube or pick an app below"));
}

void Backend::launchNetflix() {
    openService("netflix");
}

void Backend::launchYouTubeWeb() {
    launchWebApp("youtube", "https://www.youtube.com");
}

void Backend::notifyPlaybackState(bool playing, bool paused, double durationSec) {
    emit playbackStateReported(playing, paused, durationSec);
}

QVariantMap Backend::nextVideo() const {
    if (m_results.isEmpty() || m_currentUrl.isEmpty())
        return {};
    for (int i = 0; i < m_results.size(); ++i) {
        if (m_results.at(i).toMap().value("url").toString() == m_currentUrl) {
            if (i + 1 < m_results.size())
                return m_results.at(i + 1).toMap();
            return {};
        }
    }
    return {};
}

bool Backend::playNext() {
    const QVariantMap next = nextVideo();
    if (next.isEmpty())
        return false;
    playVideo(next.value("url").toString(), next.value("title").toString(),
              next.value("channel").toString(), next.value("thumbnail").toString());
    return true;
}

bool Backend::playPrevious() {
    if (m_results.isEmpty() || m_currentUrl.isEmpty())
        return false;
    for (int i = 1; i < m_results.size(); ++i) {
        if (m_results.at(i).toMap().value("url").toString() == m_currentUrl) {
            const QVariantMap prev = m_results.at(i - 1).toMap();
            playVideo(prev.value("url").toString(), prev.value("title").toString(),
                      prev.value("channel").toString(), prev.value("thumbnail").toString());
            return true;
        }
    }
    return false;
}

QString Backend::themedIcon(const QString &qrcPath, const QString &primaryHex,
                            const QString &secondaryHex) const {
    if (qrcPath.isEmpty())
        return {};
    QString resourcePath = qrcPath;
    if (resourcePath.startsWith("qrc:/"))
        resourcePath.replace(0, 5, ":/");
    QFile f(resourcePath);
    if (!f.open(QIODevice::ReadOnly))
        return qrcPath;

    QString svg = QString::fromUtf8(f.readAll());
    const QColor primary(primaryHex);
    const QString pHex = primary.isValid() ? primary.name() : QStringLiteral("#ffffff");
    const QString darkerHex = primary.isValid() ? primary.darker(135).name() : pHex;
    const QColor secondary(secondaryHex);
    const QString sHex = secondary.isValid() ? secondary.name() : QStringLiteral("#111111");

    // Re-tint all official service SVGs into the active Omarchy theme palette.
    svg.replace("#FF0000", pHex, Qt::CaseInsensitive);
    svg.replace("#FFFFFF", sHex, Qt::CaseInsensitive);
    svg.replace("#E50914", pHex, Qt::CaseInsensitive);
    svg.replace("#B20710", darkerHex, Qt::CaseInsensitive);
    svg.replace("#0779ff", pHex, Qt::CaseInsensitive);
    svg.replace("#29A9FF", pHex, Qt::CaseInsensitive);
    svg.replace("url(#radial-gradient)", pHex, Qt::CaseInsensitive);
    svg.replace("#4A7BFF", pHex, Qt::CaseInsensitive);
    svg.replace("currentColor", pHex, Qt::CaseInsensitive);
    svg.replace("#FF4C98", pHex, Qt::CaseInsensitive);
    svg.replace("#000000", darkerHex, Qt::CaseInsensitive);

    return QStringLiteral("data:image/svg+xml;base64,") + QString::fromLatin1(svg.toUtf8().toBase64());
}

void Backend::setTvMode(bool on) {
    if (m_tvMode == on)
        return;
    m_tvMode = on;
    emit tvModeChanged();
}

void Backend::refreshControlCenter() {
    // Read active Makase mode (~/.local/state/makase/current-mode).
    QString mode;
    QFile mf(QDir::homePath() + "/.local/state/makase/current-mode");
    if (mf.open(QIODevice::ReadOnly | QIODevice::Text))
        mode = QString::fromUtf8(mf.readAll()).trimmed();
    if (mode != m_makaseMode) {
        m_makaseMode = mode;
        emit makaseModeChanged();
    }

    // Query PipeWire / PulseAudio sinks via pactl (lightweight, on-demand only).
    const QString pactl = QStandardPaths::findExecutable("pactl");
    if (pactl.isEmpty())
        return;

    auto *proc = new QProcess(this);
    connect(proc, &QProcess::finished, this, [this, proc](int exitCode, QProcess::ExitStatus status) {
        const QByteArray out = proc->readAllStandardOutput();
        proc->deleteLater();
        if (status != QProcess::NormalExit || exitCode != 0)
            return;

        QString defaultSink;
        {
            QProcess def;
            def.start("pactl", {"get-default-sink"});
            if (def.waitForFinished(500))
                defaultSink = QString::fromUtf8(def.readAllStandardOutput()).trimmed();
        }

        QVariantList sinks;
        const QJsonDocument doc = QJsonDocument::fromJson(out);
        if (doc.isArray()) {
            for (const QJsonValue &v : doc.array()) {
                const QJsonObject obj = v.toObject();
                const QString name = obj.value("name").toString();
                QString desc = obj.value("description").toString();
                if (desc.isEmpty())
                    desc = name;
                if (name.isEmpty())
                    continue;
                QVariantMap item;
                item.insert("name", name);
                item.insert("description", desc);
                item.insert("active", name == defaultSink);
                item.insert("bluetooth", name.contains("bluez", Qt::CaseInsensitive));
                sinks.append(item);
            }
        }
        m_audioSinks = sinks;
        emit audioSinksChanged();
    });
    proc->start(pactl, {"-f", "json", "list", "sinks"});
}

void Backend::setAudioSink(const QString &sinkName) {
    if (sinkName.isEmpty())
        return;
    const QString pactl = QStandardPaths::findExecutable("pactl");
    if (pactl.isEmpty())
        return;
    QProcess::startDetached(pactl, {"set-default-sink", sinkName});
    for (int i = 0; i < m_audioSinks.size(); ++i) {
        QVariantMap s = m_audioSinks[i].toMap();
        s.insert("active", s.value("name").toString() == sinkName);
        m_audioSinks[i] = s;
    }
    emit audioSinksChanged();
}

void Backend::switchMakaseMode(const QString &mode) {
    if (mode.isEmpty())
        return;
    const QString makase = QStandardPaths::findExecutable("makase");
    if (!makase.isEmpty()) {
        QProcess::startDetached(makase, {"mode", mode, "--apply"});
    }
    m_makaseMode = mode;
    emit makaseModeChanged();
    setTvMode(mode == QStringLiteral("tv"));
}

QString Backend::formatTime(double seconds) const {
    return formatDurationSec(seconds);
}
