#include "backend.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTextStream>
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
      m_historyPath(historyPath.isEmpty()
                        ? QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                              + "/omarchy-streaming/history.json"
                        : historyPath) {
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
                          const QString &color, const QString &url, bool native) {
        QVariantMap s;
        s.insert("id", id);
        s.insert("name", name);
        s.insert("icon", icon);
        s.insert("color", color);
        s.insert("url", url);
        s.insert("native", native);
        m_services.append(s);
    };
    addService("youtube", "YouTube", "qrc:/icons/youtube.svg", "#FF0000", "https://www.youtube.com", true);
    addService("netflix", "Netflix", "qrc:/icons/netflix.svg", "#E50914", "https://www.netflix.com", false);
    addService("prime", "Prime Video", "qrc:/icons/prime.svg", "#00A8E1", "https://www.primevideo.com", false);
    addService("disney", "Disney+", "qrc:/icons/disney.svg", "#113CCF", "https://www.disneyplus.com", false);
    addService("max", "Max", "qrc:/icons/max.svg", "#002BE7", "https://play.max.com", false);
    addService("iplayer", "BBC iPlayer", "qrc:/icons/iplayer.svg", "#FF4C98", "https://www.bbc.co.uk/iplayer", false);

    m_siriRemoteConnected = detectSiriRemote();
    m_statusMessage = tr("Press / to search YouTube or pick an app below");
    loadHistory();
}

Backend::~Backend() {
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

void Backend::searchYouTube(const QString &query) {
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty())
        return;

    const QString ytdlp = QStandardPaths::findExecutable("yt-dlp");
    if (ytdlp.isEmpty()) {
        setStatus(tr("yt-dlp is not installed"));
        return;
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

    m_pendingQuery = trimmed;
    m_searching = true;
    emit searchingChanged();
    setStatus(tr("Searching YouTube for \"%1\"...").arg(trimmed));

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

    m_searchProc->start(ytdlp, {
        "--flat-playlist",
        "--dump-single-json",
        "--no-warnings",
        QString("ytsearch12:%1").arg(trimmed),
    });
}

void Backend::loadCategory(const QString &category) {
    const QString cat = category.trimmed();
    if (cat.isEmpty())
        return;
    if (m_activeCategory != cat) {
        m_activeCategory = cat;
        emit activeCategoryChanged();
    }
    QString query = cat;
    if (cat == "Trending")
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
    searchYouTube(query);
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
    if (browser.isEmpty()) {
        setStatus(tr("Chromium is not installed"));
        return;
    }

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
}

void Backend::openService(const QString &id) {
    if (id == "youtube") {
        closeWebService();
        return;
    }
    for (const QVariant &v : m_services) {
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

QString Backend::formatTime(double seconds) const {
    return formatDurationSec(seconds);
}
