#include "backend.h"

#include <QColor>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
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

} // namespace

Backend::Backend(QObject *parent, const QString &historyPath)
    : QObject(parent),
      m_nam(new QNetworkAccessManager(this)),
      m_historyPath(historyPath.isEmpty()
                        ? QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                              + "/omarchy-streaming/history.json"
                        : historyPath),
      m_servicesPath(historyPath.isEmpty()
                         ? QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
                               + "/omarchy-streaming/services.json"
                         : QFileInfo(historyPath).dir().filePath("services.json")),
      m_feedCachePath(historyPath.isEmpty()
                          ? QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                                + "/feeds.json"
                          : QFileInfo(historyPath).dir().filePath("feeds.json")) {
    const QString arch = QSysInfo::currentCpuArchitecture();
    const int ram = readTotalRamMb();
    const bool lowRam = (ram > 0 && ram <= 2500);
    const bool lowRamArm = (arch == "arm64" && lowRam);
    const int maxH = lowRamArm ? 720 : 1080;
    m_hwLabel = QString("%1 · %2p · libmpv").arg(arch).arg(maxH);
#ifdef OMARCHY_HAS_WEBENGINE
    m_webEngineAvailable = !lowRamArm;
#else
    m_webEngineAvailable = false;
#endif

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

    m_siriRemoteConnected = detectSiriRemote();
    m_statusMessage = tr("Press / to search YouTube or pick an app below");
    loadHistory();
    loadFeedCache();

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
    if (m_searchProc) {
        m_searchProc->disconnect(this);
        if (m_searchProc->state() != QProcess::NotRunning) {
            m_searchProc->kill();
            m_searchProc->waitForFinished(500);
        }
        m_searchProc->deleteLater();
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
    emit cookieBrowserChanged();
    saveServices();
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
    if (m_searchProc) {
        m_searchProc->disconnect(this);
        if (m_searchProc->state() != QProcess::NotRunning) {
            m_searchProc->kill();
            m_searchProc->waitForFinished(200);
        }
        m_searchProc->deleteLater();
        m_searchProc = nullptr;
    }

    m_pendingQuery = query;
    m_pendingCacheKey = cacheKey;
    m_searching = true;
    emit searchingChanged();
    setStatus(tr("Loading %1...").arg(query));

    QUrl url("https://www.youtube.com/results");
    QUrlQuery q;
    q.addQueryItem("search_query", query);
    url.setQuery(q);

    QNetworkRequest req(url);
    req.setRawHeader("User-Agent",
                     "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");
    req.setRawHeader("Accept-Language", "en-US,en;q=0.9");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    m_searchReply = m_nam->get(req);
    connect(m_searchReply, &QNetworkReply::finished, this, [this, query, cacheKey] {
        QNetworkReply *reply = m_searchReply;
        m_searchReply = nullptr;
        if (!reply)
            return;
        const QByteArray body = reply->readAll();
        const bool ok = (reply->error() == QNetworkReply::NoError);
        reply->deleteLater();

        if (ok && parseYouTubeHtml(body, query)) {
            m_searching = false;
            emit searchingChanged();
            return;
        }
        // Fallback to yt-dlp (without cookies so public search stays fast).
        startYtDlpFeed(QString("ytsearch12:%1").arg(query), query, 12, false, cacheKey);
    });
}

void Backend::startYtDlpFeed(const QString &target, const QString &label, int limit,
                             bool useCookies, const QString &cacheKey) {
    const QString ytdlp = QStandardPaths::findExecutable("yt-dlp");
    if (ytdlp.isEmpty()) {
        m_searching = false;
        emit searchingChanged();
        setStatus(tr("yt-dlp is not installed"));
        return;
    }

    if (m_searchReply) {
        m_searchReply->disconnect(this);
        m_searchReply->abort();
        m_searchReply->deleteLater();
        m_searchReply = nullptr;
    }
    if (m_searchProc) {
        m_searchProc->disconnect(this);
        if (m_searchProc->state() != QProcess::NotRunning) {
            m_searchProc->kill();
            m_searchProc->waitForFinished(300);
        }
        m_searchProc->deleteLater();
        m_searchProc = nullptr;
    }

    m_pendingQuery = label;
    m_pendingCacheKey = cacheKey;
    m_searching = true;
    emit searchingChanged();
    setStatus(tr("Loading %1...").arg(label));

    m_searchProc = new QProcess(this);
    connect(m_searchProc, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus exitStatus) {
        const QByteArray out = m_searchProc ? m_searchProc->readAllStandardOutput() : QByteArray{};
        const QByteArray err = m_searchProc ? m_searchProc->readAllStandardError() : QByteArray{};
        m_searching = false;
        emit searchingChanged();

        if (exitStatus != QProcess::NormalExit || exitCode != 0) {
            const QString msg = QString::fromUtf8(err).trimmed();
            setStatus(msg.isEmpty() ? tr("YouTube search failed") : msg.section('\n', 0, 0));
            return;
        }
        parseSearchJson(out, m_pendingQuery);
    });

    QStringList args = {
        "--flat-playlist",
        "--dump-single-json",
        "--no-warnings",
        "--playlist-end",
        QString::number(limit),
    };
    if (useCookies && !m_cookieBrowser.isEmpty()) {
        args << "--cookies-from-browser" << m_cookieBrowser;
    }
    args << target;
    m_searchProc->start(ytdlp, args);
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
        startYtDlpFeed(QStringLiteral(":ytrec"), tr("Home"), 16, true, cacheKey);
        return;
    }
    if (cat == "Subscriptions" && !m_cookieBrowser.isEmpty()) {
        startYtDlpFeed(QStringLiteral(":ytsubs"), tr("Subscriptions"), 16, true, cacheKey);
        return;
    }
    if (cat == "Watch Later" && !m_cookieBrowser.isEmpty()) {
        startYtDlpFeed(QStringLiteral(":ytwatchlater"), tr("Watch Later"), 16, true, cacheKey);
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
    m_playing = false;
    m_currentUrl.clear();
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

        QProcess::startDetached(browser, {
            QString("--app=%1").arg(url),
            QString("--user-data-dir=%1").arg(profileDir),
            QString("--class=omarchy-stream-%1").arg(id),
            "--ozone-platform-hint=auto",
            "--enable-features=VaapiVideoDecodeLinuxGL,UseOzonePlatform",
            "--no-first-run",
            "--no-default-browser-check",
        });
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
    svg.replace("#FF4C98", pHex, Qt::CaseInsensitive);
    svg.replace("#000000", darkerHex, Qt::CaseInsensitive);

    return QStringLiteral("data:image/svg+xml;base64,") + QString::fromLatin1(svg.toUtf8().toBase64());
}

QString Backend::formatTime(double seconds) const {
    return formatDurationSec(seconds);
}
