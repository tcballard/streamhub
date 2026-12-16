#include "backend.h"
#include "deviceprofile.h"
#include "tvprofile.h"
#include "innertube.h"
#include "playbackerror.h"
#include "../wpe/custom_site.h"

#include <QColor>
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTimer>
#include <QTextBoundaryFinder>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <QUrl>
#include <QUrlQuery>
#include <QVariantMap>

namespace {

// Metadata only. Audio, video and on-demand subtitle transfers belong to mpv.
// Up to six player responses and their master manifests can be cached.
constexpr qint64 MiB = 1024 * 1024;
constexpr qint64 feedLimit = 8 * MiB;
constexpr qint64 feedCacheLimit = MiB / 2;
constexpr int feedRows = 20;
constexpr int feedFreshMs = 30000;
constexpr qint64 playerLimit = 4 * MiB;
constexpr qint64 manifestLimit = MiB;
constexpr qint64 visitorLimit = MiB;
constexpr qint64 sponsorLimit = MiB / 4;
constexpr char oversized[] = "streamhubMetadataTooLarge";

// These fixed queries are the only cache keys. Typed searches, private
// libraries and browser-specific keys must never reach the public cache.
QString publicCategoryQuery(const QString &category) {
    if (category == "Trending") return QStringLiteral("trending videos this week");
    if (category == "Tech") return QStringLiteral("linux hardware tech review 4k");
    if (category == "Music") return QStringLiteral("new official music videos");
    if (category == "Gaming") return QStringLiteral("gaming trailers gameplay 4k");
    if (category == "News") return QStringLiteral("world news live highlights");
    if (category == "Science") return QStringLiteral("space science documentary 4k");
    return {};
}

bool cacheableRow(const QVariantMap &row) {
    static const QStringList fields{"id", "title", "channel", "duration", "views", "thumbnail", "heroThumbnail", "url"};
    if (row.isEmpty() || row.size() > fields.size()) return false;
    qsizetype characters = 0;
    for (auto it = row.cbegin(); it != row.cend(); ++it) {
        if (!fields.contains(it.key()) || it->metaType().id() != QMetaType::QString) return false;
        characters += it->toString().size();
        if (characters > 2048) return false;
    }
    if (row.value("title").toString().trimmed().isEmpty()) return false;
    const auto url = row.value("url").toString();
    const auto id = row.value("id").toString();
    const auto video = InnerTube::extractVideoId(url.isEmpty() ? id : url);
    return (url.isEmpty() && id.isEmpty()) || (!video.isEmpty() && (id.isEmpty() || id == video));
}

// A missing history can be created. An existing but unreadable, empty or
// oversized history may contain recoverable data, so leave it untouched.
constexpr qint64 historyLimit = MiB / 4;
bool historySnapshot(const QString &path, QByteArray &bytes, quint64 &inode, qint64 limit = historyLimit) {
    bytes.clear();
    inode = 0;
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return errno == ENOENT;
    QFile file;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        return false;
    }
    struct stat info{};
    if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)
        || !(info.st_mode & (S_IRUSR | S_IRGRP | S_IROTH))
        || info.st_size <= 0 || info.st_size > limit)
        return false;
    inode = info.st_ino;
    bytes = file.read(info.st_size + 1);
    return file.error() == QFileDevice::NoError && bytes.size() == info.st_size;
}

bool validHistoryEntry(const QJsonObject &entry) {
    // Older libraries used a video ID and had no playback position yet.
    if (entry.value("url").toString().trimmed().isEmpty()
        && entry.value("id").toString().trimmed().isEmpty()) return false;
    for (auto key : {"url", "id", "title", "thumbnail", "channel"})
        if (entry.contains(key) && !entry.value(key).isString()) return false;
    for (auto key : {"position", "duration", "progress"})
        if (entry.contains(key) && entry.value(key).toDouble(-1) < 0) return false;
    return entry.value("progress").toDouble() <= 1;
}

QNetworkReply *boundedMetadata(QNetworkReply *reply, qint64 limit) {
    // Only read the body on finished(), so bytesAvailable() counts the entire
    // decoded response even for chunked or compressed transfers. Allow one
    // extra byte so a response exactly at the limit can finish normally.
    reply->setReadBufferSize(limit + 1);
    const auto check = [reply, limit] {
        if (reply->bytesAvailable() <= limit &&
            reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() <= limit)
            return;
        if (reply->property(oversized).toBool()) return;
        reply->setProperty(oversized, true);
        if (!reply->isFinished()) reply->abort();
    };
    QObject::connect(reply, &QNetworkReply::metaDataChanged, reply, check);
    QObject::connect(reply, &QIODevice::readyRead, reply, check);
    QObject::connect(reply, &QNetworkReply::finished, reply, check);
    return reply;
}

QByteArray metadataBody(QNetworkReply *reply) {
    if (reply->error() != QNetworkReply::NoError || reply->property(oversized).toBool()
        || reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() >= 400)
        return {};
    return reply->readAll();
}

int refusalStatus(QNetworkReply *reply) {
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (playback::isRefusal(status)) return status;
    switch (reply->error()) {
    case QNetworkReply::ContentAccessDenied: return 403;
    case QNetworkReply::AuthenticationRequiredError: return 401;
    case QNetworkReply::ProxyAuthenticationRequiredError: return 407;
    default: return 0;
    }
}

bool transientPlayerFailure(QNetworkReply *reply) {
    if (reply->hasRawHeader("Retry-After") || reply->property(oversized).toBool()) return false;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status >= 400) return status == 408 || status == 502 || status == 503 || status == 504;
    const auto error = reply->error();
    return error == QNetworkReply::RemoteHostClosedError || error == QNetworkReply::TimeoutError
        || error == QNetworkReply::TemporaryNetworkFailureError;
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
    for (const char *key : {"STREAMHUB_FORM_FACTOR", "OMARCHY_FORM_FACTOR"}) {
        const QString given = qEnvironmentVariable(key).trimmed().toLower();
        if (given == "tv" || given == "tablet" || given == "phone" || given == "desktop" || given == "laptop")
            return given;
    }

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
    if (makaseMode != "desktop" && (chassisType == 8 || chassisType == 9 || chassisType == 10 || chassisType == 14))
        return QStringLiteral("laptop");
    return QStringLiteral("desktop");
}

Backend::Backend(QObject *parent, const QString &historyPath, QNetworkAccessManager *network, bool youtube, bool manageOnly)
    : QObject(parent),
      m_nam(network ? network : (manageOnly ? nullptr : new QNetworkAccessManager(this))),
      m_historyPath(historyPath.isEmpty()
                        ? QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                              + "/stream/history.json"
                        : historyPath),
      m_servicesPath(historyPath.isEmpty()
                         ? QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
                               + "/stream/services.json"
                         : QFileInfo(historyPath).dir().filePath("services.json")),
      m_launchers(historyPath),
      m_feedCachePath(historyPath.isEmpty()
                          ? QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                                + "/feeds.json"
                          : QFileInfo(historyPath).dir().filePath("feeds.json")) {
    m_youtubeMode = youtube;
    // Adopt legacy preferences on the first successful save. Listing apps
    // remains read-only and a failed migration never shadows the old file.
    if (historyPath.isEmpty() && !m_benchmark)
        m_legacyServices = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
                           + "/omarchy-streaming/services.json";
    if (historyPath.isEmpty() && !m_benchmark && !manageOnly) {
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
    const bool lowRamArm = device::smallArm();

    m_siriRemoteConnected = !manageOnly && detectSiriRemote();
    m_deviceModel = readTrimmedTextFile(QStringLiteral("/proc/device-tree/model"));
    if (m_deviceModel.isEmpty())
        m_deviceModel = readTrimmedTextFile(QStringLiteral("/sys/class/dmi/id/product_name"));
    const int chassisType = readTrimmedTextFile(QStringLiteral("/sys/class/dmi/id/chassis_type")).toInt();
    m_formFactor = classifyFormFactor(m_deviceModel, chassisType, m_makaseMode, m_siriRemoteConnected);

    m_maxHeight = device::height((lowRamArm || m_formFactor == "phone") ? 720 : 1080);
#ifdef OMARCHY_HAS_WEBENGINE
    m_webEngineAvailable = !lowRamArm && !youtube;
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

    m_defaultServices = m_allServices;
    if (!m_benchmark) loadServices();
    connect(this, &Backend::playingChanged, this, [this] {
        if (m_playing) m_wpe.close();
    });
    // Only a saved browser selection enables account access. An installed
    // browser doesn't imply a signed-in account or a request for keyring I/O.
    rebuildEnabledServices();

    if (manageOnly) return;
    m_statusMessage = tr("Press / to search YouTube or pick an app below");
    if (!m_benchmark) loadHistory();
    if (m_historyWritable && historyPath.isEmpty() && qEnvironmentVariable("OMARCHY_FORM_FACTOR") == "tv"
        && !qEnvironmentVariableIsSet("STREAMHUB_BENCH_FILE")
        && qEnvironmentVariableIsEmpty("OMARCHY_LOOK_SCREENSHOT")) {
        m_resumePath = QDir::homePath() + "/.local/state/omarchy-tv/resume.json";
        tv::publish(m_resumePath, m_history);
    }
    if (!m_benchmark) loadFeedCache();

    m_playerRetry.setSingleShot(true);
    connect(&m_playerRetry, &QTimer::timeout, this, &Backend::fetchCurrentPlayer);

    // Pre-warm TLS and YouTube visitorData so the first play skips handshake + token fetch.
    if (historyPath.isEmpty() && !qEnvironmentVariableIsSet("STREAMHUB_BENCH_FILE")
        && qEnvironmentVariableIsEmpty("OMARCHY_LOOK_SCREENSHOT")) {
        m_nam->connectToHostEncrypted(QStringLiteral("www.youtube.com"), 443);
        requestVisitorData();
    }

    // Pre-populate frame 1 immediately from disk cache on real app launch.
    if (historyPath.isEmpty() && !m_benchmark && m_cookieBrowser.isEmpty()) {
        const auto feed = m_feedCache.constFind(QStringLiteral("Trending"));
        if (feed != m_feedCache.cend()) {
            m_activeCategory = feed.key();
            m_results = feed->items;
        }
    }
}

Backend::~Backend() {
    // A remote can quit while the panel is still opening. Reap only the
    // short-lived pactl clients we own, leaving the audio server alone.
    for (auto *proc : m_audioProcesses.findChildren<QProcess *>()) {
        proc->disconnect(this);
        if (proc->state() == QProcess::Starting) proc->waitForStarted(100);
        if (proc->state() != QProcess::NotRunning) {
            proc->kill();
            proc->waitForFinished(400);
        }
    }
    for (auto *reply : {m_visitorReply, m_hlsReply}) {
        if (!reply) continue;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    cancelSearch();
    if (m_resolveReply) {
        m_resolveReply->disconnect(this);
        m_resolveReply->abort();
        m_resolveReply->deleteLater();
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
    const bool changed = m_cookieBrowser != clean;
    if (!changed && m_cookieBrowserExplicit)
        return;
    // Persist an explicit Off even if automatic detection found nothing.
    m_cookieBrowserExplicit = true;
    m_cookieBrowser = clean;
    if (!saveServices()) emit webNotice(tr("Could not save your services."));
    if (!changed) return;
    m_authLoaded = false;
    m_youtubeAuth = {};
    if (!m_activeCategory.isEmpty()) {
        cancelSearch();
        clearResults();
        emit searchingChanged();
    }
    for (auto &feed : m_feedCache) feed.freshUntil = QDeadlineTimer();
    emit cookieBrowserChanged();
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
    const QFileInfo info(f);
    if (!info.isFile() || info.isSymLink() || info.size() > feedCacheLimit || !f.open(QIODevice::ReadOnly))
        return;
    const auto bytes = f.read(feedCacheLimit + 1);
    if (bytes.size() > feedCacheLimit || f.error() != QFileDevice::NoError) return;
    const auto obj = QJsonDocument::fromJson(bytes).object();
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
        if (publicCategoryQuery(it.key()).isEmpty() || !it.value().isArray()) {
            m_feedCacheDirty = true;
            continue;
        }
        const auto entries = it.value().toArray();
        PublicFeed feed;
        for (int i = 0; i < feedRows && i < entries.size(); ++i) {
            const auto entry = entries.at(i).toObject();
            // Reject nested data before allocating a tree of QVariant objects.
            if (!std::all_of(entry.constBegin(), entry.constEnd(),
                    [](const QJsonValue &value) { return value.isString(); })) continue;
            const auto row = entry.toVariantMap();
            if (cacheableRow(row)) feed.items.append(row);
        }
        if (feed.items.size() != entries.size()) m_feedCacheDirty = true;
        if (!feed.items.isEmpty()) m_feedCache.insert(it.key(), feed);
    }
}

void Backend::rememberFeed(const QString &category, const QVariantList &items) {
    if (!m_cookieBrowser.isEmpty() || publicCategoryQuery(category).isEmpty()) return;
    auto feed = m_feedCache.find(category);
    if (feed != m_feedCache.end() && feed->items == items) {
        feed->freshUntil = QDeadlineTimer(feedFreshMs);
    } else if (items.size() > feedRows || !std::all_of(items.cbegin(), items.cend(),
                   [](const QVariant &v) { return cacheableRow(v.toMap()); })) {
        // A large response can still be displayed without keeping six such
        // responses alive in a constrained process.
        if (m_feedCache.remove(category)) m_feedCacheDirty = true;
    } else {
        m_feedCache.insert(category, PublicFeed{items, QDeadlineTimer(feedFreshMs)});
        m_feedCacheDirty = true;
    }
    if (m_feedCacheDirty) saveFeedCache();
}

void Backend::saveFeedCache() {
    if (m_feedCachePath.isEmpty() || QFileInfo(m_feedCachePath).isSymLink())
        return;
    QJsonObject obj;
    for (auto it = m_feedCache.cbegin(); it != m_feedCache.cend(); ++it)
        obj.insert(it.key(), QJsonArray::fromVariantList(it->items));
    const auto bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    // Retry failed writes even if the next public refresh returns the same rows.
    if (bytes.size() <= feedCacheLimit && tv::writePrivate(m_feedCachePath, bytes))
        m_feedCacheDirty = false;
}

void Backend::cancelSearch() {
    if (auto *reply = std::exchange(m_searchReply, nullptr)) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    m_pendingCacheKey.clear();
    m_pendingQuery.clear();
    m_searching = false;
    m_searchError.clear();
    m_searchRetryable = false;
}

void Backend::startFastSearch(const QString &query, const QString &cacheKey) {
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

    req.setTransferTimeout(10000);
    m_searchReply = boundedMetadata(m_nam->post(req, InnerTube::buildSearchPayload(query)), feedLimit);
    connect(m_searchReply, &QNetworkReply::finished, this, [this, reply = m_searchReply] { finishSearch(reply); });
}

void Backend::startBrowseFeed(const QString &browseId, const QString &label) {
    const YouTubeAuth &auth = ensureYouTubeAuth();
    if (!auth.valid()) {
        // Never label public trends as private subscriptions or Watch Later.
        m_authLoaded = false;
        m_searching = false;
        m_searchRetryable = false;
        m_searchError = tr("No YouTube sign-in found in %1.").arg(m_cookieBrowser);
        clearResults();
        setStatus(m_searchError);
        emit searchingChanged();
        return;
    }

    m_pendingQuery = label;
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

    req.setTransferTimeout(10000);
    m_searchReply = boundedMetadata(m_nam->post(req, InnerTube::buildBrowsePayload(browseId)), feedLimit);
    connect(m_searchReply, &QNetworkReply::finished, this, [this, reply = m_searchReply] { finishSearch(reply); });
}

void Backend::finishSearch(QNetworkReply *reply) {
    if (reply != m_searchReply) return;
    m_searchReply = nullptr;
    const auto cacheKey = std::exchange(m_pendingCacheKey, QString{});
    const auto error = reply->error();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 401 || status == 403) {
        m_authLoaded = false;
        m_youtubeAuth = {};
    }
    const bool tooLarge = reply->property(oversized).toBool();
    const QByteArray bytes = metadataBody(reply);
    const auto list = bytes.isEmpty() ? QVariantList{} : InnerTube::parseBrowseJson(bytes, feedRows);
    reply->deleteLater();
    m_searching = false;
    const auto previous = m_results;
    if (list.isEmpty()) {
        const bool malformed = tooLarge || (error == QNetworkReply::NoError && !QJsonDocument::fromJson(bytes).isObject());
        m_searchRetryable = error != QNetworkReply::NoError || malformed;
        if (malformed) m_searchError = tr("Could not read search results");
        else if (status < 400 && error == QNetworkReply::SslHandshakeFailedError)
            m_searchError = tr("Can't connect securely to YouTube. Check your network.");
        else if (error == QNetworkReply::TimeoutError || error == QNetworkReply::OperationCanceledError)
            m_searchError = tr("YouTube timed out");
        else if (error != QNetworkReply::NoError)
            m_searchError = tr("YouTube search failed");
        else
            m_searchError = tr("No videos found for \"%1\"").arg(m_pendingQuery);
        // Keep cached items for this feed only. Never present a previous
        // query's results as matches for a failed or empty search.
        m_results = !m_searchRetryable || cacheKey.isEmpty() ? QVariantList{} : m_feedCache.value(cacheKey).items;
        setStatus(m_searchError);
    } else {
        m_results = list;
        if (!cacheKey.isEmpty()) rememberFeed(cacheKey, list);
        setStatus(tr("%Ln videos found", "", m_results.size()));
    }
    if (m_results != previous) emit resultsChanged();
    emit searchingChanged();
}

QNetworkReply *Backend::requestPlayer(const QString &videoId) {
    QNetworkRequest req(QUrl("https://www.youtube.com/youtubei/v1/player?prettyPrint=false"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("User-Agent", InnerTube::kVisionOsUserAgent);
    if (!m_visitorData.isEmpty())
        req.setRawHeader("X-Goog-Visitor-Id", m_visitorData.toUtf8());
    req.setRawHeader("X-YouTube-Client-Name", "101");
    req.setRawHeader("X-YouTube-Client-Version", "1.02");

    req.setTransferTimeout(10000);
    return boundedMetadata(m_nam->post(req, InnerTube::buildPlayerPayload(videoId, m_visitorData)), playerLimit);
}

void Backend::forgetPlayer(const QString &id) {
    m_playerJsonCache.remove(id);
    m_hlsCache.remove(id);
    m_playerCacheOrder.removeAll(id);
}

void Backend::clearPlayerCache() {
    m_playerJsonCache.clear();
    m_hlsCache.clear();
    m_playerCacheOrder.clear();
}

void Backend::PlayerResponse::limitReuse(const ResolvedStream &stream) {
    // A signed track can have a shorter lifetime than the player response.
    // Read the absolute deadline without rewriting any signed bytes.
    static const QRegularExpression expiry(QStringLiteral(
        "(?:[?&]expire=|/expire/)([0-9]{9,12})(?=[&#/]|$)"));
    for (const auto *track : {&stream.videoUrl, &stream.audioUrl, &stream.hlsUrl, &stream.captionUrl}) {
        if (!track->contains("expire")) continue;
        const auto match = expiry.match(*track);
        if (match.hasMatch()) validUntilUtc = qMin(validUntilUtc, match.capturedView(1).toLongLong() - 30);
    }
}

bool Backend::reusablePlayer(const QString &id) {
    const auto player = m_playerJsonCache.constFind(id);
    if (player == m_playerJsonCache.cend()) return false;
    // Monotonic time can stop during suspend. Check wall time as well,
    // retaining the monotonic limit if the system clock moves backwards.
    if (!player->deadline.hasExpired() && QDateTime::currentSecsSinceEpoch() < player->validUntilUtc)
        return true;
    forgetPlayer(id);
    return false;
}

void Backend::rememberPlayer(const QString &id, const QByteArray &body, int expiresInSeconds) {
    // Do not renew a signed URL when switching quality. Keep a 30 s margin
    // for requests and buffer fill. Unknown lifetimes get a short fallback.
    const auto seconds = expiresInSeconds < 0 ? 300 : qBound(0, expiresInSeconds - 30, 3600);
    forgetPlayer(id);
    m_playerJsonCache.insert(id, PlayerResponse{body, QDeadlineTimer(seconds * 1000),
                                             QDateTime::currentSecsSinceEpoch() + seconds});
    m_playerCacheOrder.append(id);
    while (m_playerCacheOrder.size() > 6) {
        const QString oldest = m_playerCacheOrder.first();
        forgetPlayer(oldest);
    }
}

void Backend::setStreamError(const QString &err, bool refused) {
    if (m_streamError == err && m_streamRefused == refused)
        return;
    m_streamError = err;
    m_streamRefused = refused;
    emit streamErrorChanged();
}

void Backend::setResolvingStream(bool resolving) {
    if (!resolving) m_failedStart = {};
    if (m_resolvingStream == resolving)
        return;
    m_resolvingStream = resolving;
    emit resolvingStreamChanged();
}

void Backend::requestVisitorData() {
    if (m_visitorReply)
        return;

    QNetworkRequest req(QUrl("https://www.youtube.com/sw.js_data"));
    req.setRawHeader("User-Agent", InnerTube::kVisionOsUserAgent);
    req.setTransferTimeout(8000);
    m_visitorReply = boundedMetadata(m_nam->get(req), visitorLimit);
    connect(m_visitorReply, &QNetworkReply::finished, this, [this] {
        QNetworkReply *reply = m_visitorReply;
        m_visitorReply = nullptr;
        if (!reply) return;
        reply->deleteLater();
        // A refusal during startup must also stop the next pending selection.
        // Missing optional data alone does not prevent playback.
        m_visitorRefusal = refusalStatus(reply);
        const QString vd = InnerTube::extractVisitorData(metadataBody(reply));
        if (!vd.isEmpty() && vd != m_visitorData) {
            clearPlayerCache();
            m_visitorData = vd;
        }
        if (!std::exchange(m_waitingForVisitor, false)) return;
        if (reply->error() == QNetworkReply::SslHandshakeFailedError) {
            failStream(tr("Can't connect securely to YouTube. Check your network."));
            return;
        }
        fetchCurrentPlayer();
    });
}

bool Backend::repeatsFailedStart(const ResolvedStream &stream) const {
    return !m_failedStart.video.isEmpty() && stream.videoUrl == m_failedStart.video
        && stream.audioUrl == m_failedStart.audio;
}

void Backend::applyResolvedHls(const QString &videoId, bool cached) {
    const auto manifest = m_hlsCache.value(videoId);
    const int targetH = m_preferredQuality > 0 ? m_preferredQuality : m_maxHeight;
    auto stream = InnerTube::parseHlsManifest(manifest.body, targetH, manifest.captions, manifest.base,
                                                   m_preferredQuality == 0 && (device::tv() || device::smallArm()));
    // A low-resolution mux is a usable fallback when a richer manifest
    // is malformed. Keep its quality reachable when switching back.
    const auto direct = InnerTube::parsePlayerJson(m_playerJsonCache.value(videoId).json, targetH,
        m_preferredQuality == 0 && (device::tv() || device::smallArm()));
    if (!direct.videoUrl.isEmpty()) {
        const bool preferDirect = repeatsFailedStart(stream) || direct.selectedHeight > stream.selectedHeight
            || (stream.selectedHeight > targetH && direct.selectedHeight <= targetH);
        if (!stream.ok() || (preferDirect && !repeatsFailedStart(direct))) {
            const auto variants = stream.availableHeights;
            stream = direct;
            for (int h : variants) if (!stream.availableHeights.contains(h)) stream.availableHeights.append(h);
        } else {
            for (int h : direct.availableHeights) if (!stream.availableHeights.contains(h)) stream.availableHeights.append(h);
        }
        std::sort(stream.availableHeights.begin(), stream.availableHeights.end(), std::greater<int>());
    }
    if (!stream.ok()) {
        forgetPlayer(videoId);
        failStream(stream.error.isEmpty() ? tr("Could not parse video stream") : stream.error);
        return;
    }
    acceptStream(stream, cached);
}

void Backend::failStream(const QString &error, bool refused) {
    setResolvingStream(false);
    if (m_previousQuality >= 0 && m_player && m_player->loaded()) {
        // A failed quality lookup should never strand a working stream
        // behind a blocking error dialog.
        m_preferredQuality = m_previousQuality;
        m_previousQuality = -1;
        emit preferredQualityChanged();
        emit playbackNotice(tr("Quality change failed"));
        return;
    }
    m_previousQuality = -1;
    setStreamError(error, refused);
    setStatus(error);
}

void Backend::acceptStream(ResolvedStream stream, bool cached) {
    // A fresh response can repeat the exact signed pair that failed to open.
    // On Auto, prefer a lower advertised rendition within this same attempt.
    // Keep the original retry for a transient failure on a single-source clip.
    if (repeatsFailedStart(stream) && stream.selectedHeight > 1) {
        const auto id = InnerTube::extractVideoId(m_currentUrl);
        const auto limit = stream.selectedHeight - 1;
        const bool preferAvc = device::tv() || device::smallArm();
        auto lower = InnerTube::parsePlayerJson(m_playerJsonCache.value(id).json, limit, preferAvc);
        if (lower.videoUrl.isEmpty() && m_hlsCache.contains(id)) {
            const auto manifest = m_hlsCache.value(id);
            lower = InnerTube::parseHlsManifest(manifest.body, limit, manifest.captions, manifest.base, preferAvc);
        }
        if (!lower.videoUrl.isEmpty() && lower.selectedHeight <= limit && !repeatsFailedStart(lower)) {
            lower.availableHeights = stream.availableHeights;
            stream = lower;
        }
    }
    if (m_previousQuality >= 0 && m_preferredQuality > 0 && stream.selectedHeight != m_preferredQuality) {
        failStream(tr("Quality change failed"));
        return;
    }
    const auto videoId = InnerTube::extractVideoId(m_currentUrl);
    auto player = m_playerJsonCache.find(videoId);
    if (player != m_playerJsonCache.end()) player->limitReuse(stream);
    // A previously unselected quality may expire before the playing one.
    // Refresh a cache hit before replacing the picture. A newly issued
    // short-lived link can be used once and cannot trigger another fetch.
    if (cached && !reusablePlayer(videoId)) {
        resolveCurrentVideoStream(m_currentUrl);
        return;
    }
    QVariantList qualities;
    for (int h : stream.availableHeights)
        qualities.append(h);
    const bool replacing = m_previousQuality >= 0 && m_player && m_player->loaded();
    // Auto and a manual choice may resolve to the same tracks. Keep mpv's
    // buffer in that case. Equal heights alone can hide a codec or fps change.
    const bool unchanged = replacing && stream.selectedHeight == m_currentQuality
        && stream.videoUrl == m_currentVideoStreamUrl && stream.audioUrl == m_currentAudioStreamUrl
        && stream.captionUrl == m_currentCaptionUrl && qualities == m_availableQualities;
    if (replacing && !unchanged) {
        savePlayerProgress();
        m_currentResumePosition = m_player->position();
        emit currentVideoChanged();
    }
    m_previousQuality = -1;
    setResolvingStream(false);
    setStreamError({});
    if (unchanged) return;
    m_currentVideoStreamUrl = stream.videoUrl;
    m_currentAudioStreamUrl = stream.audioUrl;
    m_currentCaptionUrl = stream.captionUrl;
    m_currentQuality = stream.selectedHeight;
    if (m_sponsorBlockEnabled && !m_sponsorReply && m_sponsorSegments.isEmpty())
        fetchSponsorSegments(InnerTube::extractVideoId(m_currentUrl));
    m_availableQualities = std::move(qualities);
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
    req.setTransferTimeout(10000);
    req.setRawHeader("User-Agent", InnerTube::kVisionOsUserAgent);
    m_hlsReply = boundedMetadata(m_nam->get(req), manifestLimit);
    connect(m_hlsReply, &QNetworkReply::finished, this, [this, url, videoId, captionUrl] {
        QNetworkReply *reply = m_hlsReply;
        m_hlsReply = nullptr;
        if (!reply)
            return;
        const QByteArray body = metadataBody(reply);
        const bool tooLarge = reply->property(oversized).toBool();
        // A transport error string can contain a signed media URL.
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto error = reply->error();
        const QString netErr = QString::number(status >= 400 ? status : int(error));
        const QUrl base = reply->url();
        reply->deleteLater();

        if (!m_playing || m_currentUrl != url)
            return;

        // A timeout can fall back to a muxed track. Never route around an
        // explicit service refusal or keep its player metadata for replay.
        if (const int refused = refusalStatus(reply)) {
            forgetPlayer(videoId);
            failStream(playback::refusalMessage(refused), true);
            return;
        }
        if (status >= 400 && status < 500 && status != 408) {
            forgetPlayer(videoId);
            failStream(tr("Could not load video stream (%1)").arg(netErr));
            return;
        }
        if (body.isEmpty()) {
            const auto direct = InnerTube::parsePlayerJson(m_playerJsonCache.value(videoId).json,
                m_preferredQuality > 0 ? m_preferredQuality : m_maxHeight,
                m_preferredQuality == 0 && (device::tv() || device::smallArm()));
            if (!direct.videoUrl.isEmpty()) { acceptStream(direct, false); return; }
            forgetPlayer(videoId);
            if (tooLarge || (status < 400 && error == QNetworkReply::NoError))
                failStream(tr("Could not parse video stream"));
            else if (status < 400 && error == QNetworkReply::SslHandshakeFailedError)
                failStream(tr("Can't connect securely to the video server. Check your network."));
            else
                failStream(tr("Could not load video stream (%1)").arg(netErr));
            return;
        }
        // Resolve relative tracks against the final URL after HTTP redirects.
        m_hlsCache.insert(videoId, Manifest{body, base, captionUrl});
        applyResolvedHls(videoId, false);
    });
}

void Backend::applyResolvedPlayerJson(const QString &url, const QString &videoId,
                                      const QByteArray &json) {
    const int targetH = m_preferredQuality > 0 ? m_preferredQuality : m_maxHeight;
    const ResolvedStream stream = InnerTube::parsePlayerJson(json, targetH, m_preferredQuality == 0 && (device::tv() || device::smallArm()));
    if (!stream.ok()) {
        failStream(!stream.error.isEmpty() ? stream.error : tr("Video unavailable"), stream.refused);
        return;
    }

    const bool cached = m_playerJsonCache.contains(videoId);
    if (!cached)
        rememberPlayer(videoId, json, stream.expiresInSeconds);
    // Prefer single-variant HLS playlist parsing so libmpv opens 1 video + 1 audio
    // stream immediately instead of probing all 30+ master HLS variants.
    if (!stream.hlsUrl.isEmpty() && (stream.videoUrl.isEmpty() || repeatsFailedStart(stream) ||
        (stream.selectedHeight < targetH && (m_preferredQuality > 0 || stream.selectedHeight < 480)))) {
        m_playerJsonCache[videoId].limitReuse(stream);
        fetchHlsManifest(url, videoId, stream.hlsUrl, stream.captionUrl);
        return;
    }

    acceptStream(stream, cached);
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

    QNetworkRequest request(url);
    request.setTransferTimeout(10000);
    m_sponsorReply = boundedMetadata(m_nam->get(request), sponsorLimit);
    connect(m_sponsorReply, &QNetworkReply::finished, this, [this, videoId] {
        QNetworkReply *reply = m_sponsorReply;
        m_sponsorReply = nullptr;
        if (!reply)
            return;
        const QByteArray body = metadataBody(reply);
        reply->deleteLater();
        if (body.isEmpty() || InnerTube::extractVideoId(m_currentUrl) != videoId)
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
    if (m_preferredQuality == height || m_previousQuality >= 0)
        return;
    m_canRetryStart = false;
    m_failedStart = {};
    if (m_player && m_player->loaded() && !InnerTube::extractVideoId(m_currentUrl).isEmpty())
        m_previousQuality = m_preferredQuality;
    m_selectedAt = device::nowMs();
    m_preferredQuality = height;
    emit preferredQualityChanged();

    if (m_playing && !m_currentUrl.isEmpty()) {
        const QString videoId = InnerTube::extractVideoId(m_currentUrl);
        if (!videoId.isEmpty()) {
            // An active replacement captures its actual position in acceptStream.
            // Leave no pending seek when the request fails or keeps the same file.
            if (m_previousQuality < 0 && m_currentResumePosition != currentPosition) {
                m_currentResumePosition = qMax(0.0, currentPosition);
                emit currentVideoChanged();
            }
            if (!reusablePlayer(videoId)) {
                resolveCurrentVideoStream(m_currentUrl);
            } else if (m_hlsCache.contains(videoId)) {
                applyResolvedHls(videoId, true);
            } else {
                applyResolvedPlayerJson(m_currentUrl, videoId, m_playerJsonCache.value(videoId).json);
            }
        }
    }
}

void Backend::setSponsorBlockEnabled(bool on) {
    if (m_sponsorBlockEnabled == on)
        return;
    m_sponsorBlockEnabled = on;
    emit sponsorBlockChanged();
    if (!saveServices()) emit webNotice(tr("Could not save your services."));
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

bool Backend::refreshFailedStart(bool allowRefresh) {
    // A provider can issue a valid manifest whose media server fails to
    // open. Refresh once using the same session and selection timestamp.
    // Never refresh an explicit service refusal, a raw URL or an active file.
    if (!m_playing || m_resolvingStream || (m_player && m_player->loaded()) ||
        !m_streamError.isEmpty() || m_currentVideoStreamUrl.isEmpty())
        return false;
    const QString id = InnerTube::extractVideoId(m_currentUrl);
    if (id.isEmpty()) return false;
    // The final failed pair must not poison the next selection either.
    forgetPlayer(id);
    const bool canRefresh = m_canRetryStart;
    m_canRetryStart = false;
    if (!allowRefresh || !canRefresh || m_preferredQuality > 0) return false;
    m_failedStart = {m_currentVideoStreamUrl, m_currentAudioStreamUrl};
    resolveCurrentVideoStream(m_currentUrl);
    return true;
}

void Backend::retryCurrentVideo() {
    if (!m_playing || m_currentUrl.isEmpty())
        return;
    m_previousQuality = -1;
    m_canRetryStart = false;
    m_failedStart = {};
    // A failed load leaves the previous resume request intact. Once a file
    // has made progress prefer that position, even after MPV_EVENT_END_FILE.
    if (m_player && !m_currentVideoStreamUrl.isEmpty() && m_player->position() > 3 &&
        m_player->duration() > m_player->position() + 5) {
        m_currentResumePosition = m_player->position();
        emit currentVideoChanged();
    }
    m_selectedAt = device::nowMs();
    // A manual retry starts a new visitor session. No other video's signed
    // links or parsed manifests should outlive the session that issued them.
    clearPlayerCache();
    m_visitorData.clear();
    m_visitorRefusal = 0;
    resolveCurrentVideoStream(m_currentUrl);
}

void Backend::fetchCurrentPlayer() {
    if (!m_playing || !m_resolvingStream || m_resolveReply || m_hlsReply) return;
    if (const int refused = std::exchange(m_visitorRefusal, 0)) {
        failStream(playback::refusalMessage(refused), true);
        return;
    }

    const auto url = m_currentUrl;
    const auto videoId = InnerTube::extractVideoId(url);
    if (videoId.isEmpty()) return;
    m_resolveReply = requestPlayer(videoId);
    connect(m_resolveReply, &QNetworkReply::finished, this, [this, url, videoId] {
        QNetworkReply *reply = m_resolveReply;
        m_resolveReply = nullptr;
        if (!reply)
            return;
        const QByteArray body = metadataBody(reply);
        const bool tooLarge = reply->property(oversized).toBool();
        // A transport error string can contain a signed media URL.
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto error = reply->error();
        reply->deleteLater();

        if (!m_playing || m_currentUrl != url)
            return;

        if (const int refused = refusalStatus(reply)) {
            failStream(playback::refusalMessage(refused), true);
            return;
        }
        if (!body.isEmpty()) {
            applyResolvedPlayerJson(url, videoId, body);
            return;
        }
        // Share one retry budget with mpv. A dropped connection during
        // resolution must not start a chain of subsequent media retries.
        if (m_canRetryStart && m_preferredQuality == 0 && transientPlayerFailure(reply)) {
            m_canRetryStart = false;
            m_playerRetry.start(450);
            return;
        }
        if (tooLarge || (status < 400 && error == QNetworkReply::NoError))
            failStream(tr("Could not parse video stream"));
        else if (status < 400 && error == QNetworkReply::SslHandshakeFailedError)
            failStream(tr("Can't connect securely to YouTube. Check your network."));
        else
            failStream(tr("Could not connect to YouTube (%1)").arg(status >= 400 ? status : int(error)));
    });
}

void Backend::resolveCurrentVideoStream(const QString &url) {
    m_playerRetry.stop();
    m_waitingForVisitor = false;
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

    if (m_previousQuality < 0) {
        m_currentVideoStreamUrl.clear();
        m_currentAudioStreamUrl.clear();
        m_currentCaptionUrl.clear();
        m_currentQuality = 0;
        m_availableQualities.clear();
    }
    setStreamError({});
    setResolvingStream(true);

    const QString videoId = InnerTube::extractVideoId(url);
    if (videoId.isEmpty()) {
        fetchSponsorSegments({});
        setResolvingStream(false);
        m_currentVideoStreamUrl = url;
        emit streamReady(m_currentVideoStreamUrl, {}, {});
        return;
    }

    if (m_previousQuality < 0) fetchSponsorSegments({});

    // Reuse a completed manifest for a recently selected video.
    if (reusablePlayer(videoId)) {
        if (m_hlsCache.contains(videoId)) applyResolvedHls(videoId, true);
        else applyResolvedPlayerJson(url, videoId, m_playerJsonCache.value(videoId).json);
        return;
    }

    if (!m_visitorData.isEmpty() || m_visitorRefusal) {
        fetchCurrentPlayer();
    } else {
        m_waitingForVisitor = true;
        requestVisitorData();
    }
}

QString Backend::deleteLastCharacter(const QString &text) const {
    // Qt's JS string iterator can split UTF-16 pairs. Delete a full grapheme,
    // including any combining marks, variation selectors or emoji joiners.
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    finder.toEnd();
    const auto boundary = finder.toPreviousBoundary();
    return boundary > 0 ? text.left(boundary) : QString();
}

void Backend::retrySearch() {
    if (!m_searchRetryable || m_searching) return;
    if (!m_activeCategory.isEmpty()) loadCategory(m_activeCategory);
    else searchYouTube(m_pendingQuery);
}

void Backend::searchYouTube(const QString &query) {
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty())
        return;
    cancelSearch();
    if (!m_activeCategory.isEmpty()) {
        m_activeCategory.clear();
        emit activeCategoryChanged();
    }
    clearResults();
    startFastSearch(trimmed);
}

void Backend::loadCategory(const QString &category) {
    const QString cat = category.trimmed();
    if (cat.isEmpty())
        return;
    cancelSearch();
    const bool changed = m_activeCategory != cat;
    if (changed) {
        m_activeCategory = cat;
        emit activeCategoryChanged();
    }

    const auto query = publicCategoryQuery(cat);
    const auto cacheKey = m_cookieBrowser.isEmpty() && !query.isEmpty() ? cat : QString{};
    auto feed = m_feedCache.find(cacheKey);
    const bool cached = feed != m_feedCache.end();
    // Selecting the current tab is an explicit refresh, including Retry.
    // Only an actual response renews freshness. Opening the tab does not.
    const bool fresh = changed && cached && !feed->freshUntil.hasExpired();
    if (cached && !fresh) feed->freshUntil = QDeadlineTimer();
    const auto items = cached ? feed->items : QVariantList{};
    if (m_results != items) {
        m_results = items;
        emit resultsChanged();
    }
    if (fresh) {
        setStatus(tr("%Ln videos found", "", m_results.size()));
        emit searchingChanged();
        return;
    }

    if (cat == "Home" && !m_cookieBrowser.isEmpty()) {
        startBrowseFeed(QStringLiteral("FEwhat_to_watch"), tr("Home"));
        return;
    }
    if (cat == "Subscriptions" && !m_cookieBrowser.isEmpty()) {
        startBrowseFeed(QStringLiteral("FEsubscriptions"), tr("Subscriptions"));
        return;
    }
    if (cat == "Watch Later" && !m_cookieBrowser.isEmpty()) {
        startBrowseFeed(QStringLiteral("VLWL"), tr("Watch Later"));
        return;
    }
    const auto fallback = cat == "Home" ? publicCategoryQuery("Trending") : cat;
    startFastSearch(query.isEmpty() ? fallback : query, cacheKey);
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
    emit resultsChanged();
    if (m_results.isEmpty()) {
        setStatus(tr("No videos found for \"%1\"").arg(query));
    } else {
        setStatus(tr("%Ln videos found", "", m_results.size()));
    }
    return true;
}

void Backend::loadHistory() {
    if (!historySnapshot(m_historyPath, m_historySnapshot, m_historyInode))
        return;
    if (m_historySnapshot.isEmpty()) {
        m_historyWritable = true;
        return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(m_historySnapshot);
    if (!doc.isArray())
        return;
    m_historyWritable = true;
    for (const QJsonValue &v : doc.array()) {
        const auto entry = v.toObject();
        if (!validHistoryEntry(entry)) {
            m_historyWritable = false;
            continue;
        }
        m_history.append(entry.toVariantMap());
    }
    emit historyChanged();
}

void Backend::saveHistory() {
    if (!m_historyWritable || m_historyPath.isEmpty())
        return;
    QElapsedTimer save;
    qint64 elapsed = 0;
    if (m_selectedAt > 0 && qEnvironmentVariableIsSet("STREAMHUB_STATS")) {
        elapsed = device::nowMs() - m_selectedAt;
        save.start();
    }
    QDir().mkpath(QFileInfo(m_historyPath).absolutePath());
    QJsonArray arr;
    for (const QVariant &v : m_history)
        arr.append(QJsonObject::fromVariantMap(v.toMap()));
    const auto bytes = QJsonDocument(arr).toJson(QJsonDocument::Compact);
    QSaveFile file(m_historyPath);
    struct stat replacement{};
    if (bytes.size() > historyLimit || !file.open(QIODevice::WriteOnly)
        || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        || file.write(bytes) != bytes.size() || ::fstat(file.handle(), &replacement) != 0)
        return;
    // A different instance may have saved, removed or replaced the file since
    // launch. Compare just before the atomic commit, then keep our own snapshot.
    QByteArray current;
    quint64 inode = 0;
    if (!historySnapshot(m_historyPath, current, inode)
        || inode != m_historyInode || current != m_historySnapshot) {
        m_historyWritable = false;
        return;
    }
    if (file.commit()) {
        m_historySnapshot = bytes;
        m_historyInode = replacement.st_ino;
        if (!m_resumePath.isEmpty()) tv::publish(m_resumePath, m_history);
    }
    if (save.isValid())
        std::fprintf(stderr, "streamhub-event {\"event\":\"save\",\"elapsed_ms\":%lld,\"duration_us\":%lld}\n",
                     static_cast<long long>(elapsed), static_cast<long long>(save.nsecsElapsed() / 1000));
}

bool Backend::resumeLatest() {
    const auto item = tv::resumeEntry(m_history);
    if (item.isEmpty()) return false;
    const auto url = item.value("url").toString();
    if (m_playing && InnerTube::extractVideoId(m_currentUrl) == InnerTube::extractVideoId(url)) return true;
    playVideo(url, item.value("title").toString(), {}, {}, item.value("position").toDouble());
    return true;
}

void Backend::updatePlayerState() {
    const bool active = m_playing && m_player && m_player->loaded();
    if (active) m_canRetryStart = false;
    else m_previousPosition = 0;
    updateCheckpointClock();
    notifyPlaybackState(active, active && m_player->paused(), active ? m_player->duration() : 0);
    emit controlsChanged();
}

void Backend::updateCheckpointClock() {
    const bool advancing = m_playing && m_player && m_player->loaded()
        && !m_player->paused() && !m_player->buffering();
    if (advancing == (m_checkpointStarted >= 0)) return;
    const auto now = device::nowMs();
    if (advancing) {
        m_checkpointStarted = now;
    } else {
        m_remainingCheckpointMs -= now - m_checkpointStarted;
        m_checkpointStarted = -1;
    }
}

uint Backend::playbackControls() const {
    if (!m_playing || !m_player || !m_player->loaded()) return 0;
    uint flags = 1;
    if (m_player->seekable()) flags |= 2;
    if (m_player->captionsAvailable()) flags |= 4;
    if (m_player->paused()) flags |= 32;
    for (int i = 0; i < m_results.size(); ++i) {
        if (m_results[i].toMap().value("url").toString() != m_currentUrl) continue;
        if (i > 0) flags |= 8;
        if (i + 1 < m_results.size()) flags |= 16;
        break;
    }
    return flags;
}

void Backend::savePlayerProgress() {
    if (m_player && m_player->loaded() && m_player->position() > 0)
        recordProgress(m_player->position(), m_player->duration());
}

void Backend::attachPlayer(MpvItem *player) {
    if (m_player == player) return;
    if (m_player) disconnect(m_player, nullptr, this, nullptr);
    m_player = player;
    if (!player) {
        updateCheckpointClock();
        return;
    }
    connect(player, &MpvItem::loadedChanged, this, &Backend::updatePlayerState);
    // Keep the picture playing if an independent track fails. Only an
    // explicit replay or quality change should request fresh tracks.
    const auto discardTracks = [this] {
        if (m_playing) forgetPlayer(InnerTube::extractVideoId(m_currentUrl));
    };
    connect(player, &MpvItem::audioUnavailable, this, discardTracks);
    connect(player, &MpvItem::captionsUnavailable, this, discardTracks);
    // Evict immediately, even if the viewer presses Back while libmpv's
    // final HTTP diagnostic is still in flight.
    connect(player, &MpvItem::sourceFailed, this, discardTracks);
    connect(player, &MpvItem::pausedChanged, this, &Backend::updatePlayerState);
    connect(player, &MpvItem::pausedChanged, this, [this, player] {
        if (player->paused()) savePlayerProgress();
    });
    connect(player, &MpvItem::bufferingChanged, this, &Backend::updateCheckpointClock);
    connect(player, &MpvItem::durationChanged, this, &Backend::updatePlayerState);
    connect(player, &MpvItem::seekableChanged, this, &Backend::controlsChanged);
    connect(player, &MpvItem::captionsAvailableChanged, this, &Backend::controlsChanged);
    connect(player, &MpvItem::speedChanged, this, &Backend::controlsChanged);
    connect(player, &MpvItem::volumeChanged, this, &Backend::controlsChanged);
    connect(player, &MpvItem::positionChanged, this, [this, player] {
        if (!player->loaded()) return;
        const double position = player->position();
        const double step = position - m_previousPosition;
        m_previousPosition = position;
        if (position <= 0) return;
        if (!player->paused() && !player->buffering()) emit playbackProgress();
        // Store actual seek results (including paused seeks) rather than the
        // requested target. A normal time-pos update is about 250 ms apart.
        if (player->paused() || step < -0.5 || step > 2.0)
            savePlayerProgress();
        // Count only active playback. Ensure the first checkpoint qualifies
        // for Continue Watching even at reduced speed or after a short seek.
        if (m_checkpointStarted < 0 || position < 5 || player->duration() <= 1) return;
        const auto now = device::nowMs();
        if (now - m_checkpointStarted >= m_remainingCheckpointMs) {
            savePlayerProgress();
            m_checkpointStarted = now;
            m_remainingCheckpointMs = 15000;
        }
    });
    connect(player, &MpvItem::playbackEnded, this, [this, player] {
        recordProgress(player->duration(), player->duration());
    });
    updatePlayerState();
}

void Backend::playVideo(const QString &url, const QString &title,
                        const QString &channel, const QString &thumbnail,
                        double resumeAt) {
    if (url.isEmpty())
        return;
    if (m_player) {
        savePlayerProgress();
        m_player->stop();
    }
    m_previousQuality = -1;
    // Quality choices describe this video's tracks. The next item may have
    // a different set, and should start with the device's automatic limit.
    if (m_preferredQuality && m_currentUrl != url) {
        m_preferredQuality = 0;
        emit preferredQualityChanged();
    }
    m_canRetryStart = true;
    m_failedStart = {};
    m_checkpointStarted = -1;
    m_remainingCheckpointMs = 5000;
    m_previousPosition = 0;
    m_selectedAt = device::nowMs();
    m_currentUrl = url;
    m_currentTitle = title;
    m_currentChannel = channel;
    m_currentThumbnail = thumbnail;
    m_currentResumePosition = resumeAt > 3.0 ? resumeAt : 0.0;

    emit currentVideoChanged();
    if (!m_playing) {
        m_playing = true;
        emit playingChanged();
    }
    setStatus(tr("Playing: %1").arg(title));
    resolveCurrentVideoStream(url);
}

void Backend::recordProgress(double position, double duration) {
    if (m_benchmark || m_currentUrl.isEmpty() || duration <= 1.0 || position <= 0 ||
        !std::isfinite(position) || !std::isfinite(duration))
        return;
    // A failed, cancelled or still-resolving item must not evict a real video.
    QVariantMap top;
    int found = -1;
    for (int i = 0; i < m_history.size(); ++i) {
        if (m_history[i].toMap().value("url").toString() == m_currentUrl) {
            top = m_history[i].toMap();
            found = i;
            break;
        }
    }
    top.insert("url", m_currentUrl);
    top.insert("title", m_currentTitle);
    if (!m_currentChannel.isEmpty()) top.insert("channel", m_currentChannel);
    if (!m_currentThumbnail.isEmpty()) top.insert("thumbnail", m_currentThumbnail);
    const double clamped = qBound(0.0, position, duration);
    if (found == 0 && qFuzzyCompare(top.value("position").toDouble(), clamped)
        && qFuzzyCompare(top.value("duration").toDouble(), duration))
        return;
    top.insert("position", clamped);
    top.insert("duration", duration);
    top.insert("progress", qBound(0.0, clamped / duration, 1.0));
    if (found >= 0) m_history.removeAt(found);
    m_history.prepend(top);
    while (m_history.size() > 12) m_history.removeLast();
    emit historyChanged();
    saveHistory();
}

void Backend::stopPlayback() {
    if (!m_playing)
        return;
    savePlayerProgress();
    if (m_player) m_player->stop();
    attachPlayer(nullptr);
    m_playerRetry.stop();
    m_waitingForVisitor = false;
    fetchSponsorSegments({});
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
    m_previousQuality = -1;
    m_canRetryStart = false;
    m_playing = false;
    m_currentUrl.clear();
    m_currentVideoStreamUrl.clear();
    m_currentAudioStreamUrl.clear();
    m_currentCaptionUrl.clear();
    m_currentQuality = 0;
    m_availableQualities.clear();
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

bool Backend::youtubeVideo() const {
    return !InnerTube::extractVideoId(m_currentUrl).isEmpty();
}

bool Backend::watchInBrowser() const {
    return !m_tvMode && m_formFactor != "phone" && m_formFactor != "tablet";
}

bool Backend::hasWebPlayer() const {
    const QFileInfo player(QCoreApplication::applicationDirPath() + "/streamhub-wpe");
    return player.isFile() && player.isExecutable();
}

void Backend::openWatchPage() {
    // A deliberate viewer action only. Never pass a signed track, cookies,
    // the incoming query string or an arbitrary URL to another application.
    const auto video = InnerTube::extractVideoId(m_currentUrl);
    if (!m_playing || video.isEmpty()) return;
    const auto url = QStringLiteral("https://www.youtube.com/watch?v=") + video;
    if (watchInBrowser()) {
        if (QDesktopServices::openUrl(QUrl(url))) stopPlayback();
        else emit webNotice(tr("Could not open the browser."));
    } else {
        launchWebApp("youtube", url, WebLaunch::WatchPage);
    }
}

void Backend::launchWebApp(const QString &id, const QString &url, WebLaunch mode) {
    // 1. Prefer lightweight native Wayland WPE WebKit (~180 MB RAM, zero browser chrome,
    //    ideal for 2 GB aarch64 devices like Apple TV HD / iPad mini 4).
    QString wpe = QCoreApplication::applicationDirPath() + "/streamhub-wpe";
    const bool dedicated = mode == WebLaunch::Dedicated;
    if (!hasWebPlayer()) {
        if (mode != WebLaunch::Standard) {
            emit webNotice(tr("Install the matching StreamHub launcher and player first."));
            return;
        }
        wpe = QStandardPaths::findExecutable("streamhub-wpe");
    }
    if (!wpe.isEmpty()) {
        const QUrl target(url);
        if (!target.isValid() || target.host().isEmpty()
            || (target.scheme() != "http" && target.scheme() != "https")) {
            emit webNotice(tr("Check the service address and try again."));
            return;
        }
        if (m_playing) stopPlayback();
        QString name;
        for (const auto &entry : m_allServices) {
            const auto service = entry.toMap();
            if (service.value("id").toString() == id && !service.value("custom").toBool())
                name = service.value("name").toString();
        }
        QStringList args;
        if (m_tvMode || QSysInfo::currentCpuArchitecture() == "arm64")
            args << "--fullscreen";
        if (dedicated) args << "--provider" << id;
        else if (!name.isEmpty()) args << "--title" << QString("StreamHub — %1").arg(name);
        emit webNotice(name.isEmpty() ? tr("Opening web player…") : tr("Opening %1…").arg(name));
        m_externalServiceId = id;
        // Track the endpoint even for ID-based launches so reusing an ID
        // after editing its address cannot reactivate the previous page.
        // Dedicated WPE never receives this value through argv or stdin.
        m_wpe.open(wpe, args, target.toEncoded(), [this, mode](bool failed) {
            m_externalServiceId.clear();
            if (!failed) emit webNotice({});
            else if (mode == WebLaunch::WatchPage)
                emit webNotice(tr("Could not open YouTube. Select the video to try again."));
            else emit webNotice(tr("The web player stopped. Select the service to retry."));
        });
        return;
    }

    // Custom addresses are private. External browser fallbacks would
    // expose the whole URL through their process command line.
    if (id.startsWith("custom-")) {
        emit webNotice(tr("Install the matching StreamHub launcher and player first."));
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
    emit webNotice(tr("No browser is installed"));
}

QString Backend::servicesSource() const {
    const QFileInfo current(m_servicesPath);
    if (!m_legacyServices.isEmpty() && !current.exists() && !current.isSymLink()
        && QFileInfo::exists(m_legacyServices)) return m_legacyServices;
    return m_servicesPath;
}

namespace {
bool profileShape(const QJsonObject &root) {
    if ((root.contains("custom") && !root.value("custom").isArray())
        || (root.contains("enabled") && !root.value("enabled").isObject())
        || (root.contains("sponsorblock") && !root.value("sponsorblock").isBool())
        || (root.contains("youtube_cookies") && !root.value("youtube_cookies").isString())) return false;
    for (const auto &state : root.value("enabled").toObject())
        if (!state.isBool()) return false;
    QSet<QString> seen;
    for (const auto &value : root.value("custom").toArray()) {
        const auto service = value.toObject();
        const auto id = service.value("id").toString();
        if (!id.startsWith("custom-") || !ProviderApps::validId(id) || seen.contains(id)
            || !ProviderApps::validName(service.value("name").toString())
            || !web::custom::validUrl(service.value("url").toString().toStdString())
            || (service.contains("enabled") && !service.value("enabled").isBool())
            || (service.contains("badge") && !service.value("badge").isString())
            || (service.contains("icon") && (!service.value("icon").isString() || !service.value("icon").toString().isEmpty()))
            || (service.contains("color") && !QColor(service.value("color").toString()).isValid())
            || (service.contains("native") && !service.value("native").isBool())
            || (service.contains("custom") && !service.value("custom").isBool())) return false;
        seen.insert(id);
    }
    return true;
}

// Refuse ambiguous JSON (Qt would otherwise discard duplicate members)
// and documents deeper than the standalone reader can handle.
qsizetype profileKeys(const QJsonValue &value, int depth = 0) {
    if (depth >= 24) return -1;
    qsizetype count = 0;
    const auto sum = [&](const auto &children) -> qsizetype {
        for (const auto &child : children) {
            const auto keys = profileKeys(child, depth + 1);
            if (keys < 0) return -1;
            count += keys;
        }
        return count;
    };
    if (value.isArray()) return sum(value.toArray());
    if (value.isObject()) {
        const auto object = value.toObject();
        count = object.size();
        return sum(object);
    }
    return count;
}
}

void Backend::loadServices() {
    QByteArray data;
    quint64 inode;
    const bool wasWritable = m_servicesWritable;
    m_servicesWritable = false;
    const auto source = servicesSource();
    if (!m_launchers.safeProfile(source) || !historySnapshot(source, data, inode, MiB)) return;
    const auto digest = inode ? QCryptographicHash::hash(data, QCryptographicHash::Sha256) : QByteArray{};
    if (wasWritable && digest == m_servicesSnapshot) {
        m_servicesWritable = true;
        return;
    }
    if (!inode) {
        m_allServices = m_defaultServices;
        m_cookieBrowser.clear();
        m_cookieBrowserExplicit = false;
        m_sponsorBlockEnabled = false;
        m_servicesSnapshot.clear();
        m_servicesWritable = true;
        return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(data);
    if (!doc.isObject() || data.contains("\\u0000")
        || profileKeys(doc.object()) != qsizetype(web::custom::members(data.toStdString())))
        return;
    const QJsonObject root = doc.object();
    if (!profileShape(root)) return;
    m_allServices = m_defaultServices;
    m_cookieBrowser.clear();
    m_cookieBrowserExplicit = false;
    m_sponsorBlockEnabled = false;
    m_servicesSnapshot = digest;
    m_servicesWritable = true;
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
        QVariantMap svc = v.toObject().toVariantMap();
        svc.insert("custom", true);
        svc.insert("native", false);
        if (!svc.contains("enabled"))
            svc.insert("enabled", true);
        m_allServices.append(svc);
    }
}

bool Backend::saveServices() {
    using Result = ProviderApps::Result;
    return m_launchers.withLock([this] {
        return saveServicesLocked() ? Result::Ok : Result::ProfileFailed;
    }) == Result::Ok;
}

bool Backend::saveServicesLocked() {
    if (!m_servicesWritable || m_servicesPath.isEmpty() || !m_launchers.safeProfile(m_servicesPath)
        || !QDir().mkpath(QFileInfo(m_servicesPath).absolutePath()) || !m_launchers.safeProfile(m_servicesPath))
        return false;
    // Never overwrite another instance's preference change or an edited file.
    QByteArray previous;
    quint64 inode;
    const QString source = servicesSource();
    if (!m_launchers.safeProfile(source) || !historySnapshot(source, previous, inode, MiB)
        || (inode ? QCryptographicHash::hash(previous, QCryptographicHash::Sha256) : QByteArray{}) != m_servicesSnapshot)
        return false;
    QJsonObject root;
    if (inode) {
        const auto saved = QJsonDocument::fromJson(previous);
        // Leave a damaged profile intact for recovery and retain unknown
        // keys from other versions of the app.
        if (!saved.isObject()) return false;
        root = saved.object();
    }
    QJsonObject enabledObj = root.value("enabled").toObject();
    QJsonArray customArr;
    for (const QVariant &v : m_allServices) {
        const QVariantMap svc = v.toMap();
        if (svc.value("custom").toBool()) {
            customArr.append(QJsonObject::fromVariantMap(svc));
        } else {
            enabledObj.insert(svc.value("id").toString(), svc.value("enabled").toBool());
        }
    }
    root.insert("enabled", enabledObj);
    root.insert("custom", customArr);
    if (m_cookieBrowserExplicit || !m_cookieBrowser.isEmpty())
        root.insert("youtube_cookies", m_cookieBrowser);
    root.insert("sponsorblock", m_sponsorBlockEnabled);
    const auto json = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (json.size() > MiB) return false;
    if (source == m_servicesPath && json == previous && QFileInfo(m_servicesPath).permissions() ==
        (QFile::ReadOwner | QFile::ReadUser | QFile::WriteOwner | QFile::WriteUser)) return true;
    QSaveFile f(m_servicesPath);
    f.setDirectWriteFallback(false);
    QByteArray check;
    quint64 checkedInode;
    const bool saved = f.open(QIODevice::WriteOnly)
        && f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        && f.write(json) == json.size() && source == servicesSource()
        && m_launchers.safeProfile(m_servicesPath) && m_launchers.safeProfile(source)
        && historySnapshot(source, check, checkedInode, MiB) && check == previous && checkedInode == inode
        && f.commit();
    if (saved) m_servicesSnapshot = QCryptographicHash::hash(json, QCryptographicHash::Sha256);
    return saved;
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

void Backend::setProviderError(const QString &message) {
    if (m_providerError == message) return;
    m_providerError = message;
    emit providerErrorChanged();
}

void Backend::refreshProviderApps() {
    setProviderError({});
    // Pick up external CLI changes at the point of use, without a watcher
    // or a background service. A stale dialog still fails safely on save.
    if (!m_benchmark) {
        const auto old = m_servicesSnapshot;
        const auto cookies = m_cookieBrowser;
        const bool sponsor = m_sponsorBlockEnabled;
        loadServices();
        if (old != m_servicesSnapshot) {
            rebuildEnabledServices();
            if (cookies != m_cookieBrowser) {
                m_authLoaded = false;
                m_youtubeAuth = {};
                emit cookieBrowserChanged();
            }
            if (sponsor != m_sponsorBlockEnabled) emit sponsorBlockChanged();
        }
    }
    if (!m_servicesWritable) setProviderError(tr("Could not read your services. Your settings are unchanged."));
    const auto visible = m_launchers.visible(m_allServices);
    if (m_providerApps == visible) return;
    m_providerApps = visible;
    emit providerAppsChanged();
}

bool Backend::saveServiceApp(const QVariantMap &service, bool enabled) {
    const auto result = m_launchers.publish(service, enabled, [this] { return saveServicesLocked(); });
    using Result = ProviderApps::Result;
    QString message;
    switch (result) {
    case Result::Ok: refreshProviderApps(); return true;
    case Result::Unknown: message = tr("Invalid provider name or ID."); break;
    case Result::Conflict: message = tr("An existing shortcut or icon has been edited. Kept it unchanged."); break;
    case Result::MissingPlayer: message = tr("Install the matching StreamHub launcher and player first."); break;
    case Result::WriteFailed: message = tr("Could not update the app launcher."); break;
    case Result::ProfileFailed: message = tr("Could not save your services."); break;
    case Result::Recovery: message = tr("Check the launcher files before trying again."); break;
    }
    setProviderError(message);
    emit webNotice(message);
    return false;
}

void Backend::toggleService(const QString &id) {
    for (const QVariant &item : m_allServices) {
        const auto service = item.toMap();
        if (service.value("id").toString() == id) {
            setProviderApp(id, id == "youtube" ? !m_providerApps.contains(id) : !service.value("enabled").toBool());
            return;
        }
    }
}

bool Backend::setProviderApp(const QString &id, bool enabled) {
    setProviderError({});
    for (int i = 0; i < m_allServices.size(); ++i) {
        QVariantMap svc = m_allServices[i].toMap();
        if (svc.value("id").toString() != id)
            continue;
        const QVariantMap before = svc;
        // YouTube remains the home view even without a separate app icon.
        svc.insert("enabled", id == "youtube" || enabled);
        m_allServices[i] = svc;
        if (!saveServiceApp(svc, enabled)) {
            m_allServices[i] = before;
            return false;
        }
        if (!enabled && id != "youtube" && (m_activeServiceId == id || m_externalServiceId == id))
            closeWebService();
        rebuildEnabledServices();
        return true;
    }
    setProviderError(tr("Unknown provider."));
    return false;
}

bool Backend::addCustomService(const QString &name, const QString &url, const QString &color) {
    return saveCustomService(name, url, color, {}, false);
}

bool Backend::importProvider(const QString &name, const QString &url, const QString &color, const QString &requestedId) {
    return saveCustomService(name, url, color, requestedId, true);
}

bool Backend::saveCustomService(const QString &name, const QString &url, const QString &color,
                                const QString &requestedId, bool importing) {
    setProviderError({});
    const QString cleanName = name.trimmed();
    QString cleanUrl = url.trimmed();
    if (!ProviderApps::validName(cleanName) || cleanUrl.isEmpty())
        return false;
    if (!cleanUrl.startsWith("http://", Qt::CaseInsensitive)
        && !cleanUrl.startsWith("https://", Qt::CaseInsensitive)) {
        // A bare host with a numeric port is valid, including local servers.
        static const QRegularExpression otherScheme("^[a-zA-Z][a-zA-Z0-9+.-]*:(?![0-9]+([/?#]|$))");
        if (otherScheme.match(cleanUrl).hasMatch()) return false;
        cleanUrl.prepend("https://");
    }
    // QUrl silently drops a trailing empty port while normalising a URL.
    static const QRegularExpression missingPort("^https?://[^/?#]*:(?:[/#?]|$)", QRegularExpression::CaseInsensitiveOption);
    if (missingPort.match(cleanUrl).hasMatch()) return false;
    const QUrl target(cleanUrl, QUrl::StrictMode);
    if (!target.isValid() || target.host().isEmpty() || target.authority().contains('@')
        || target.port() == 0 || target.toEncoded().size() > 8190)
        return false;
    cleanUrl = target.toString(QUrl::FullyEncoded);
    if (!web::custom::validUrl(cleanUrl.toStdString())) return false;
    const QString tint = color.trimmed().isEmpty() ? QStringLiteral("#7aa2f7") : color.trimmed();
    if (!QColor(tint).isValid()) return false;

    QString id = cleanName.toLower();
    id.remove(QRegularExpression("[^a-z0-9]+"));
    id.truncate(32);
    if (id.isEmpty())
        id = "custom";
    QString uniqueId = requestedId.isEmpty() ? "custom-" + id : requestedId;
    if (!uniqueId.startsWith("custom-") || !ProviderApps::validId(uniqueId)) return false;
    if (importing) {
        for (const auto &item : std::as_const(m_allServices)) {
            const auto previous = item.toMap();
            if (previous.value("id").toString() != uniqueId) continue;
            if (previous.value("name") != cleanName || previous.value("url") != cleanUrl
                || QColor(previous.value("color").toString()) != QColor(tint)) {
                setProviderError(tr("This app ID is already in use."));
                return false;
            }
            return setProviderApp(uniqueId, true);
        }
    }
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
    svc.insert("badge", ProviderApps::badge(cleanName));
    svc.insert("color", tint);
    svc.insert("url", cleanUrl);
    svc.insert("native", false);
    svc.insert("enabled", true);
    svc.insert("custom", true);
    m_allServices.append(svc);
    if (!saveServiceApp(svc, true)) {
        m_allServices.removeLast();
        return false;
    }
    rebuildEnabledServices();
    return true;
}

void Backend::removeCustomService(const QString &id) {
    setProviderError({});
    for (int i = 0; i < m_allServices.size(); ++i) {
        const QVariantMap svc = m_allServices[i].toMap();
        if (svc.value("id").toString() == id && svc.value("custom").toBool()) {
            m_allServices.removeAt(i);
            if (!saveServiceApp(svc, false)) {
                m_allServices.insert(i, svc);
                return;
            }
            if (m_activeServiceId == id || m_externalServiceId == id)
                closeWebService();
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
    const auto serviceForId = [this, &id]() -> QVariantMap {
        for (const auto &item : std::as_const(m_allServices)) {
            const auto service = item.toMap();
            if (service.value("id").toString() == id) return service;
        }
        return {};
    };
    auto svc = serviceForId();
    if (id.startsWith("custom-")) {
        // A separate CLI can disable, remove or replace a service while
        // the Hub is showing its old card. Validate again before opening
        // even a Hub-only service or an already-running browser.
        const auto previous = svc.value("url");
        refreshProviderApps();
        svc = serviceForId();
        if (!m_servicesWritable || !svc.value("enabled").toBool() || svc.value("url") != previous) {
            emit webNotice(m_providerError.isEmpty() ? tr("Review this app in Apps & accounts.") : m_providerError);
            return;
        }
    }
    if (!svc.isEmpty()) {
        const QString name = svc.value("name").toString();
        const QString url = svc.value("url").toString();
        // A published service has one web profile and window identity whether
        // launched from the Hub or from its icon. Check just this entry on
        // selection. Hub-only services keep their previous browser sessions.
        const bool dedicated = !m_benchmark && m_launchers.visible({svc}).contains(id);
        if (dedicated) {
            if (!hasWebPlayer()) {
                emit webNotice(tr("Install the matching StreamHub launcher and player first."));
                return;
            }
            if (!m_activeWebUrl.isEmpty()) closeWebService();
            launchWebApp(id, url, WebLaunch::Dedicated);
        } else if (m_webEngineAvailable) {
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

void Backend::viewRaised() {
    // Raising the Hub is a focus change. A published provider retains
    // its page until explicit closure, replacement or native playback.
    if (!m_webEngineAvailable && !m_wpe.dedicated()) closeWebService();
}

void Backend::closeWebService() {
    m_wpe.close();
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

void Backend::setYoutubeMode(bool youtube) {
    if (youtube == m_youtubeMode) return;
    closeWebService();
    m_youtubeMode = youtube;
    emit youtubeModeChanged();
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

    if (!m_audioBusy) queryAudioSinks();
}

void Backend::queryAudioSinks(const QString &switchError) {
    const QString pactl = QStandardPaths::findExecutable("pactl");
    if (pactl.isEmpty()) {
        m_audioSinks.clear();
        m_audioBusy = false;
        m_audioError = tr("Audio service unavailable");
        emit audioSinksChanged();
        return;
    }

    m_audioBusy = true;
    m_audioError.clear();
    emit audioSinksChanged();
    auto *proc = new QProcess(&m_audioProcesses);
    auto *def = new QProcess(&m_audioProcesses);
    auto publish = [this, proc, def, switchError, remaining = std::make_shared<int>(2)] {
        if (--*remaining) return;
        proc->deleteLater();
        def->deleteLater();
        auto success = [](QProcess *p) {
            return p->error() != QProcess::FailedToStart && p->exitStatus() == QProcess::NormalExit
                && p->exitCode() == 0;
        };
        const auto doc = success(proc) ? QJsonDocument::fromJson(proc->readAllStandardOutput()) : QJsonDocument();
        const auto current = success(def) ? QString::fromUtf8(def->readAllStandardOutput()).trimmed() : QString();
        m_audioSinks.clear();
        for (const auto &v : doc.array()) {
            const auto obj = v.toObject();
            const auto name = obj.value("name").toString();
            // PipeWire's fallback dummy device cannot produce audible output.
            if (name.isEmpty() || name == "auto_null") continue;
            const auto description = obj.value("description").toString();
            m_audioSinks.append(QVariantMap{
                {"name", name}, {"description", description.isEmpty() ? name : description},
                {"active", name == current}, {"bluetooth", name.contains("bluez", Qt::CaseInsensitive)}
            });
        }
        m_audioError = doc.isArray() ? switchError : tr("Audio service unavailable");
        m_audioBusy = false;
        emit audioSinksChanged();
    };
    for (auto *p : {proc, def}) {
        connect(p, &QProcess::finished, this, publish);
        connect(p, &QProcess::errorOccurred, this, [publish](auto error) {
            if (error == QProcess::FailedToStart) publish();
        });
        QTimer::singleShot(2500, p, [p] { if (p->state() != QProcess::NotRunning) p->kill(); });
    }
    def->start(pactl, {"get-default-sink"});
    proc->start(pactl, {"-f", "json", "list", "sinks"});
}

void Backend::setAudioSink(const QString &sinkName) {
    if (m_audioBusy || sinkName.isEmpty()) return;
    const auto matches = [&sinkName](const QVariant &entry) {
        const auto sink = entry.toMap();
        return sink.value("name").toString() == sinkName && !sink.value("active").toBool();
    };
    if (std::none_of(m_audioSinks.cbegin(), m_audioSinks.cend(), matches)) return;
    const QString pactl = QStandardPaths::findExecutable("pactl");
    if (pactl.isEmpty()) {
        queryAudioSinks();
        return;
    }
    m_audioBusy = true;
    m_audioError.clear();
    emit audioSinksChanged();
    auto *proc = new QProcess(&m_audioProcesses);
    auto finish = [this, proc](bool ok) {
        proc->deleteLater();
        queryAudioSinks(ok ? QString() : tr("Could not switch audio output"));
    };
    connect(proc, &QProcess::finished, this, [finish](int code, QProcess::ExitStatus status) {
        finish(!code && status == QProcess::NormalExit);
    });
    connect(proc, &QProcess::errorOccurred, this, [finish](auto error) {
        if (error == QProcess::FailedToStart) finish(false);
    });
    proc->start(pactl, {"set-default-sink", sinkName});
    QTimer::singleShot(2500, proc, [proc] { if (proc->state() != QProcess::NotRunning) proc->kill(); });
}

void Backend::switchMakaseMode(const QString &mode) {
    if (mode.isEmpty() || m_modePending)
        return;
    const auto executable = QStandardPaths::findExecutable("makase");
    if (executable.isEmpty()) {
        setStatus(tr("Makase is unavailable"));
        return;
    }
    m_modePending = true;
    auto *proc = new QProcess(this);
    connect(proc, &QProcess::errorOccurred, this, [this, proc](auto error) {
        if (error != QProcess::FailedToStart) return;
        m_modePending = false;
        proc->deleteLater();
        setStatus(tr("Makase is unavailable"));
    });
    connect(proc, &QProcess::finished, this, [this, proc, mode](int code, QProcess::ExitStatus status) {
        m_modePending = false;
        proc->deleteLater();
        if (status != QProcess::NormalExit || code) {
            setStatus(tr("Could not apply %1 mode").arg(mode));
            return;
        }
        m_makaseMode = mode;
        emit makaseModeChanged();
        setTvMode(mode == QStringLiteral("tv"));
    });
    proc->start(executable, {"mode", mode, "--apply", "--no-launch"});
}

QString Backend::formatTime(double seconds) const {
    return formatDurationSec(seconds);
}
