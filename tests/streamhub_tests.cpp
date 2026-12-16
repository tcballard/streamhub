#include <cstring>
#include <sys/stat.h>
#ifdef __linux__
#include <cerrno>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif
#include <QDBusConnection>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "deviceprofile.h"
#include "tvprofile.h"
#include "waylandidle.h"
#include "../remote/gen1.h"
#include "cookiereader.h"
#include "innertube.h"
#include "mediacontrol.h"
#include "mpvitem.h"
#include "theme.h"
#include "translator.h"

namespace {
// Some restricted sessions allow socket creation but deny bind(2). Only
// skip when an independent system call is refused in our own scratch folder.
bool unixSocketsBlocked() {
#ifdef __linux__
    QTemporaryDir dir;
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const auto path = QFile::encodeName(dir.filePath("probe"));
    if (!dir.isValid() || path.size() >= qsizetype(sizeof(address.sun_path))) return false;
    std::memcpy(address.sun_path, path.constData(), path.size());
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return errno == EPERM || errno == EACCES;
    const bool denied = ::bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0
        && (errno == EPERM || errno == EACCES);
    ::close(fd);
    return denied;
#else
    return false;
#endif
}

// Complete one request at a time, without DNS, cookies or a network connection.
class PlayerReply : public QNetworkReply {
public:
    explicit PlayerReply(const QNetworkRequest &request, QObject *parent) : QNetworkReply(parent) {
        setRequest(request);
        setUrl(request.url());
        open(ReadOnly | Unbuffered);
    }
    void abort() override {
        if (isFinished()) return;
        setError(OperationCanceledError, "aborted");
        setFinished(true);
        emit finished();
    }
    void announceLength(qint64 size) {
        setHeader(QNetworkRequest::ContentLengthHeader, size);
        emit metaDataChanged();
    }
    void httpError(int status, bool retryAfter = false) {
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        if (retryAfter) setRawHeader("Retry-After", "60");
        setError(status >= 500 ? UnknownServerError : UnknownContentError, "fixture");
        setFinished(true);
        emit finished();
    }
    void disconnected() {
        setError(RemoteHostClosedError, "private connection details");
        setFinished(true);
        emit finished();
    }
    void tlsFailure() {
        setError(SslHandshakeFailedError, "private diagnostic https://test.invalid/?signature=secret");
        setFinished(true);
        emit finished();
    }
    void appendChunk(const QByteArray &bytes) {
        if (isFinished()) return;
        m_data += bytes;
        emit readyRead();
    }
    void deliver(QByteArray bytes) {
        if (isFinished()) return;
        if (m_data.isEmpty()) m_data = std::move(bytes);
        else m_data += bytes;
        setFinished(true);
        emit readyRead();
        emit finished();
    }
    qint64 bytesAvailable() const override { return m_data.size() + QNetworkReply::bytesAvailable(); }
protected:
    qint64 readData(char *dest, qint64 size) override {
        if (m_data.isEmpty()) return -1;
        size = qMin(size, qint64(m_data.size()));
        std::memcpy(dest, m_data.constData(), size);
        m_data.remove(0, size);
        return size;
    }
private:
    QByteArray m_data;
};

class PlayerNetwork : public QNetworkAccessManager {
public:
    QList<PlayerReply *> requests;
    QNetworkReply *createRequest(Operation, const QNetworkRequest &req, QIODevice *) override {
        auto *reply = new PlayerReply(req, this);
        requests.append(reply);
        return reply;
    }
};

QByteArray feedFixture(int group, int rows = 1) {
    QJsonArray results;
    for (int i = 0; i < rows; ++i) {
        const auto id = QString::number(10000000000LL + group * 20 + i);
        results.append(QJsonObject{{"videoRenderer", QJsonObject{
            {"videoId", id}, {"title", QJsonObject{{"simpleText", "Clip " + id}}},
            {"trackingParams", QString(2600, 'x')}}}});
    }
    return QJsonDocument(QJsonObject{{"contents", results}}).toJson(QJsonDocument::Compact);
}

// Atomic QSaveFile commits replace the file, even when its bytes are unchanged.
quint64 cacheInode(const QString &path) {
    struct stat info{};
    return ::stat(QFile::encodeName(path).constData(), &info) == 0 ? info.st_ino : 0;
}

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Text passed to qsTr(), tr() or QCoreApplication::translate(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                const bool explicitContext = word == "translate" &&
                    QStringView(code).first(start).endsWith(u"QCoreApplication::");
                if ((!explicitContext && word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (explicitContext) {
                    QString context;
                    if (i < code.size() && code[i] == '"') literal(&context);
                    skipSpace();
                    if (context.isEmpty() || i >= code.size() || code[i] != ',') {
                        *problems << info.fileName() + ": missing literal context: " + code.mid(start, 40);
                        continue;
                    }
                    ++i;
                    skipSpace();
                }
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class OmarchyStreamingTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        qmlRegisterType<MpvItem>("OmarchyStreaming", 1, 0, "MpvItem");
    }

    void parseSearchJsonExtractsVideos() {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Backend backend(nullptr, profile.filePath("history.json"));
        const QByteArray sample =
            "{\"entries\":["
            "{\"id\":\"dQw4w9WgXcQ\",\"title\":\"Test Video One\",\"channel\":\"Channel A\",\"duration_string\":\"3:32\",\"view_count\":1250000,\"url\":\"https://www.youtube.com/watch?v=dQw4w9WgXcQ\"},"
            "{\"id\":\"abc12345678\",\"title\":\"Test Video Two\",\"uploader\":\"Uploader B\",\"duration\":125,\"view_count\":42000}"
            "]}";
        QVERIFY(backend.parseSearchJson(sample, "test"));
        QCOMPARE(backend.results().size(), 2);

        const QVariantMap first = backend.results().at(0).toMap();
        QCOMPARE(first.value("title").toString(), QString("Test Video One"));
        QCOMPARE(first.value("channel").toString(), QString("Channel A"));
        QCOMPARE(first.value("duration").toString(), QString("3:32"));
        QCOMPARE(first.value("views").toString(), QString("1.3M views"));
        QCOMPARE(first.value("thumbnail").toString(), QString("https://i.ytimg.com/vi/dQw4w9WgXcQ/hqdefault.jpg"));
        QCOMPARE(first.value("url").toString(), QString("https://www.youtube.com/watch?v=dQw4w9WgXcQ"));

        const QVariantMap second = backend.results().at(1).toMap();
        QCOMPARE(second.value("channel").toString(), QString("Uploader B"));
        QCOMPARE(second.value("duration").toString(), QString("2:05"));
        QCOMPARE(second.value("views").toString(), QString("42K views"));
        QCOMPARE(second.value("url").toString(), QString("https://www.youtube.com/watch?v=abc12345678"));

        QVERIFY(!backend.parseSearchJson("not json", "bad"));

        // Native C++ ytInitialData HTML search parser (used for sub-second search).
        const QByteArray sampleHtml =
            "<script>var ytInitialData = {\"contents\":{\"twoColumnSearchResultsRenderer\":{"
            "\"primaryContents\":{\"sectionListRenderer\":{\"contents\":[{\"itemSectionRenderer\":{"
            "\"contents\":[{\"videoRenderer\":{\"videoId\":\"xyz98765432\","
            "\"title\":{\"runs\":[{\"text\":\"Fast Native Search\"}]},"
            "\"ownerText\":{\"runs\":[{\"text\":\"Omarchy\"}]},"
            "\"lengthText\":{\"simpleText\":\"8:15\"},"
            "\"shortViewCountText\":{\"simpleText\":\"99K views\"}}}]}}]}}}}};</script>";
        QVERIFY(backend.parseYouTubeHtml(sampleHtml, "fast"));
        QCOMPARE(backend.results().size(), 1);
        const QVariantMap fastItem = backend.results().first().toMap();
        QCOMPARE(fastItem.value("title").toString(), QString("Fast Native Search"));
        QCOMPARE(fastItem.value("channel").toString(), QString("Omarchy"));
        QCOMPARE(fastItem.value("duration").toString(), QString("8:15"));
        QCOMPARE(fastItem.value("views").toString(), QString("99K views"));
        QCOMPARE(fastItem.value("url").toString(), QString("https://www.youtube.com/watch?v=xyz98765432"));

        // Pure C++ InnerTube player stream resolver & SAPISIDHASH.
        QCOMPARE(InnerTube::extractVideoId("https://www.youtube.com/watch?v=dQw4w9WgXcQ"), QString("dQw4w9WgXcQ"));
        QCOMPARE(InnerTube::extractVideoId("https://youtu.be/dQw4w9WgXcQ"), QString("dQw4w9WgXcQ"));
        const QByteArray samplePlayer =
            "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"adaptiveFormats\":["
            "{\"mimeType\":\"video/mp4; codecs=\\\"avc1.640028\\\"\",\"height\":1080,\"bitrate\":4000000,\"url\":\"https://example.invalid/v1080\"},"
            "{\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d401f\\\"\",\"height\":720,\"bitrate\":2000000,\"url\":\"https://example.invalid/v720\"},"
            "{\"mimeType\":\"audio/webm; codecs=\\\"opus\\\"\",\"bitrate\":136000,\"url\":\"https://example.invalid/a136\"}"
            "]}}";
        const ResolvedStream r720 = InnerTube::parsePlayerJson(samplePlayer, 720);
        QVERIFY(r720.ok());
        QCOMPARE(r720.videoUrl, QString("https://example.invalid/v720"));
        QCOMPARE(r720.audioUrl, QString("https://example.invalid/a136"));
        const ResolvedStream r1080 = InnerTube::parsePlayerJson(samplePlayer, 1080);
        QCOMPARE(r1080.videoUrl, QString("https://example.invalid/v1080"));
        QVERIFY(CookieReader::makeSapisidHash("testsid", 1700000000).startsWith("SAPISIDHASH 1700000000_"));

        // 2025/2026 YouTube Home lockupViewModel parser.
        const QByteArray sampleLockup =
            "{\"lockupViewModel\":{\"contentId\":\"1-qrTfUTAC4\",\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\","
            "\"contentImage\":{\"thumbnailViewModel\":{\"overlays\":[{\"thumbnailBottomOverlayViewModel\":{"
            "\"badges\":[{\"thumbnailBadgeViewModel\":{\"text\":\"11:18\"}}]}}]}},"
            "\"metadata\":{\"lockupMetadataViewModel\":{\"title\":{\"content\":\"Home Feed Video\"},"
            "\"metadata\":{\"contentMetadataViewModel\":{\"metadataRows\":["
            "{\"metadataParts\":[{\"text\":{\"content\":\"My Channel\"}}]},"
            "{\"metadataParts\":[{\"text\":{\"content\":\"250K views\"}}]}]}}}}}}";
        const QVariantList homeList = InnerTube::parseBrowseJson(sampleLockup, 10);
        QCOMPARE(homeList.size(), 1);
        QCOMPARE(homeList.first().toMap().value("title").toString(), QString("Home Feed Video"));
        QCOMPARE(homeList.first().toMap().value("channel").toString(), QString("My Channel"));
        QCOMPARE(homeList.first().toMap().value("duration").toString(), QString("11:18"));
        QCOMPARE(homeList.first().toMap().value("views").toString(), QString("250K views"));
    }

    void directLauncherUsesPublicDefaultsAndHonoursSavedSettings() {
        QTemporaryDir profile;
        PlayerNetwork network;
        QVERIFY(profile.isValid());
        const auto history = profile.filePath("history.json");
        {
            Backend native(nullptr, history, &network, true);
            QVERIFY(native.youtubeMode());
            QVERIFY(native.cookieBrowser().isEmpty());
            QVERIFY(!native.sponsorBlockEnabled());
            QVERIFY(!native.webEngineAvailable());
            native.setSponsorBlockEnabled(true);
            native.setCookieBrowser("fixture");
        }
        Backend reopened(nullptr, history, &network, true);
        QVERIFY(reopened.sponsorBlockEnabled());
        QCOMPARE(reopened.cookieBrowser(), "fixture");
        reopened.setYoutubeMode(false);
        reopened.setYoutubeMode(true);
        QCOMPARE(reopened.cookieBrowser(), "fixture");
        QCOMPARE(network.requests.size(), 0);
    }

    void emptyResultsDoNotShowStaleVideos() {
        QTemporaryDir profile;
        PlayerNetwork network;
        QVERIFY(write(profile.filePath("feeds.json"),
            "{\"Trending\":[{\"title\":\"old\"}],\"Home:old\":[{\"title\":\"private\"}]}"));
        Backend backend(nullptr, profile.filePath("history.json"), &network, true);
        backend.loadCategory("Trending");
        QCOMPARE(backend.results().size(), 1);
        network.requests.last()->deliver("{\"contents\":[]}");
        QVERIFY(backend.results().isEmpty());
        QVERIFY(!backend.searchRetryable());
        backend.loadCategory("Trending");
        network.requests.last()->deliver("<html>broken</html>");
        QVERIFY(backend.searchRetryable());
        QCOMPARE(backend.results().size(), 1);
        backend.searchYouTube("another query");
        QCOMPARE(backend.submittedQuery(), "another query");
        network.requests.last()->deliver("<html>broken</html>");
        QVERIFY(backend.searchRetryable());
        QVERIFY(backend.results().isEmpty());
        QCOMPARE(backend.submittedQuery(), "another query");
        backend.loadCategory("Tech");
        QVERIFY(backend.submittedQuery().isEmpty());
        network.requests.last()->deliver("{\"contents\":[{\"videoRenderer\":{\"videoId\":\"abcdefghijk\",\"title\":{\"simpleText\":\"fresh\"}}}]}");
        QFile feeds(profile.filePath("feeds.json"));
        QVERIFY(feeds.open(QFile::ReadOnly));
        const auto data = feeds.readAll();
        QVERIFY(data.contains("fresh"));
        QVERIFY(!data.contains("private"));
    }

    void publicCategoryRevisitsAvoidRequestsAndWrites() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network, true);
        const auto path = dir.filePath("feeds.json");
        const QStringList categories{"Trending", "Tech", "Music", "Gaming", "News", "Science"};
        QList<QByteArray> replies;
        for (int i = 0; i < categories.size(); ++i) {
            replies.append(feedFixture(i, 20));
            backend.loadCategory(categories[i]);
            QCOMPARE(network.requests.size(), i + 1);
            network.requests.last()->deliver(replies.last());
            QCOMPARE(backend.results().size(), 20);
        }
        QVERIFY(cacheInode(path));
        QVERIFY(!(QFile::permissions(path) & (QFile::ReadGroup | QFile::ReadOther)));
        QSignalSpy changes(&backend, &Backend::resultsChanged);
        QSignalSpy states(&backend, &Backend::searchingChanged);
        int posts = 0, writes = 0;
        QElapsedTimer elapsed;
        elapsed.start();
        for (int i = 0; i < 120; ++i) {
            const int group = i % categories.size();
            const auto before = cacheInode(path);
            const auto requests = network.requests.size();
            backend.loadCategory(categories[group]);
            if (network.requests.size() > requests) {
                ++posts;
                network.requests.last()->deliver(replies[group]);
            }
            if (cacheInode(path) != before) ++writes;
            QCOMPARE(backend.activeCategory(), categories[group]);
            QVERIFY(!backend.searching() && backend.searchError().isEmpty());
            QCOMPARE(backend.results().size(), 20);
            QCOMPARE(backend.results().first().toMap().value("id").toString(), QString::number(10000000000LL + group * 20));
        }
        qInfo("120 public category revisits, %d requests, %d disk writes, %lld us including checks",
              posts, writes, static_cast<long long>(elapsed.nsecsElapsed() / 1000));
        QCOMPARE(posts, 0);
        QCOMPARE(writes, 0);
        QCOMPARE(changes.count(), 120);
        QCOMPARE(states.count(), 120);

        const auto before = cacheInode(path);
        backend.loadCategory(categories.last()); // Explicit refresh.
        QVERIFY(backend.searching());
        QCOMPARE(network.requests.size(), categories.size() + 1);
        network.requests.last()->deliver(replies.last());
        QCOMPARE(cacheInode(path), before);
        QCOMPARE(changes.count(), 120); // No grid reset on an unchanged refresh.
        QCOMPARE(states.count(), 122);
    }

    void publicFeedCancellationExpiryAndRetry() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        PlayerNetwork network;
        const auto path = dir.filePath("history.json");
        Backend backend(nullptr, path, &network, true);
        backend.loadCategory("Music");
        network.requests.last()->deliver(feedFixture(0));
        const auto original = backend.results();
        const auto until = backend.m_feedCache.value("Music").freshUntil;
        QVERIFY(until.remainingTime() > 0 && until.remainingTime() <= 30000);
        backend.searchYouTube("unrelated");
        auto *late = network.requests.last();
        backend.loadCategory("Music");
        QCOMPARE(late->error(), QNetworkReply::OperationCanceledError);
        QVERIFY(!backend.searching() && backend.submittedQuery().isEmpty());
        QCOMPARE(backend.results(), original);
        QVERIFY(backend.m_feedCache.value("Music").freshUntil == until); // Non-sliding.
        backend.loadCategory("Tech");
        auto *tech = network.requests.last();
        late->httpError(403); // Even a late finish must not consume the new reply.
        QVERIFY(backend.searching() && backend.searchError().isEmpty());
        tech->deliver(feedFixture(1));
        backend.loadCategory("News");
        auto *aborted = network.requests.last();
        backend.loadCategory("Music");
        QCOMPARE(aborted->error(), QNetworkReply::OperationCanceledError);
        QCOMPARE(backend.results(), original);
        QVERIFY(!backend.searching());

        backend.loadCategory("Music");
        network.requests.last()->httpError(503);
        QVERIFY(backend.searchRetryable() && !backend.searchError().isEmpty());
        backend.loadCategory("Tech");
        QVERIFY(!backend.searching() && !backend.searchRetryable() && backend.searchError().isEmpty());
        backend.loadCategory("Music"); // A failed refresh invalidates freshness.
        QVERIFY(backend.searching());
        QCOMPARE(backend.results(), original);
        network.requests.last()->httpError(503);
        backend.retrySearch();
        QVERIFY(backend.searching());
        network.requests.last()->deliver(feedFixture(2));
        QVERIFY(!backend.searchRetryable() && backend.results() != original);
        const auto refreshed = backend.results();
        backend.loadCategory("Tech");
        backend.m_feedCache["Music"].freshUntil.setRemainingTime(0);
        backend.loadCategory("Music");
        QVERIFY(backend.searching());
        QCOMPARE(backend.results(), refreshed);
        network.requests.last()->deliver(feedFixture(2));
        Backend reopened(nullptr, path, &network, true);
        reopened.loadCategory("Music");
        QVERIFY(reopened.searching()); // A disk snapshot is never fresh.
        QCOMPARE(reopened.results(), refreshed);
    }

    void privateAndTypedResultsNeverEnterPublicCache() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        PlayerNetwork network;
        const auto path = dir.filePath("feeds.json");
        const auto history = dir.filePath("history.json");
        QJsonObject categories;
        for (auto key : {"Home", "Subscriptions", "Watch Later", "Home:fixture", "Music:fixture", "unknown"})
            categories.insert(key, QJsonArray{QJsonObject{{"title", "private"}}});
        QVERIFY(write(path, QJsonDocument(categories).toJson()));
        Backend backend(nullptr, history, &network, true);
        QVERIFY(backend.m_feedCache.isEmpty());
        backend.loadCategory("Music");
        network.requests.last()->deliver(feedFixture(0));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(file.readAll()).object().keys(), QStringList{"Music"});
        file.close();
        const auto generation = cacheInode(path);
        for (int i = 0; i < 2; ++i) {
            backend.searchYouTube("Music");
            QVERIFY(backend.searching() && backend.results().isEmpty());
            network.requests.last()->deliver(feedFixture(1));
            backend.loadCategory("Music");
            QVERIFY(!backend.searching());
            QCOMPARE(backend.results().first().toMap().value("id").toString(), "10000000000");
        }
        backend.loadCategory("unlisted");
        network.requests.last()->deliver(feedFixture(2));
        backend.loadCategory("News");
        auto *pending = network.requests.last();
        backend.setCookieBrowser("fixture");
        QCOMPARE(pending->error(), QNetworkReply::OperationCanceledError);
        for (auto name : {"Music", "Tech", "Music"}) {
            backend.loadCategory(name);
            QVERIFY(backend.searching() && backend.results().isEmpty());
            network.requests.last()->deliver(feedFixture(3));
        }
        backend.loadCategory("Subscriptions");
        QVERIFY(!backend.searching() && backend.results().isEmpty());
        QVERIFY(!backend.searchError().isEmpty());
        backend.setCookieBrowser({});
        backend.loadCategory("Music");
        QVERIFY(backend.searching());
        QCOMPARE(backend.results().first().toMap().value("id").toString(), "10000000000");
        QCOMPARE(cacheInode(path), generation);
        QCOMPARE(backend.m_feedCache.size(), 1);
    }

    void feedCacheBoundsAndWriteRetry() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        PlayerNetwork network;
        const auto path = dir.filePath("feeds.json");
        const auto history = dir.filePath("history.json");
        QJsonArray rows;
        for (int i = 0; i < 50; ++i) rows.append(QJsonObject{{"title", "Old"}});
        const auto bytes = QJsonDocument(QJsonObject{{"Tech", rows}, {"News", QJsonArray{
            1, false, QJsonObject{}, QJsonObject{{"title", "hidden"}, {"url", "file:///fixture"}},
            QJsonObject{{"title", "bad"}, {"extra", QJsonArray{}}}}}}).toJson();
        QVERIFY(write(path, bytes.leftJustified(512 * 1024 + 1, ' ')));
        {
            Backend oversized(nullptr, history, &network, true);
            QVERIFY(oversized.m_feedCache.isEmpty());
        }
        QVERIFY(write(path, bytes));
        Backend backend(nullptr, history, &network, true);
        QCOMPARE(backend.m_feedCache.size(), 1);
        backend.loadCategory("Tech");
        QCOMPARE(backend.results().size(), 20);
        QVERIFY(QFile::remove(path));
        QVERIFY(QDir().mkdir(path)); // Force an atomic write failure even as root.
        network.requests.last()->deliver(feedFixture(0));
        QVERIFY(backend.m_feedCacheDirty);
        QVERIFY(QDir().rmdir(path));
        backend.loadCategory("Tech");
        network.requests.last()->deliver(feedFixture(0));
        QVERIFY(cacheInode(path));
        QVERIFY(!backend.m_feedCacheDirty);
        const auto before = cacheInode(path);
        backend.loadCategory("News");
        network.requests.last()->deliver(QByteArray(R"({"videoRenderer":{"videoId":"abcdefghijk","title":{"simpleText":")")
                                          + QByteArray(5000, 's') + "\"}}}");
        QCOMPARE(backend.results().size(), 1);
        QVERIFY(!backend.m_feedCache.contains("News"));
        QCOMPARE(cacheInode(path), before);
        QVERIFY(QFileInfo(path).size() < 512 * 1024);
    }

    void oversizedFeedCanBeRetried() {
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network, true);
        const int limit = 8 * 1024 * 1024;
        backend.searchYouTube("sample");
        auto *reply = network.requests.last();
        reply->announceLength(limit + 1);
        QCOMPARE(reply->error(), QNetworkReply::OperationCanceledError);
        QVERIFY(!backend.searching());
        QVERIFY(backend.searchRetryable());
        QCOMPARE(backend.searchError(), "Could not read search results");

        backend.retrySearch();
        reply = network.requests.last();
        // Chunked responses have no Content-Length. The next byte over the
        // budget must abort immediately, before the server sends finished().
        reply->appendChunk(QByteArray(limit / 2, ' '));
        reply->appendChunk(QByteArray(limit / 2, ' '));
        QVERIFY(backend.searching());
        reply->appendChunk(" ");
        QCOMPARE(reply->error(), QNetworkReply::OperationCanceledError);
        QVERIFY(!backend.searching());
        QVERIFY(backend.searchRetryable());
        QVERIFY(backend.results().isEmpty());

        backend.retrySearch();
        reply = network.requests.last();
        reply->announceLength(limit);
        const QByteArray result = "{\"videoRenderer\":{\"videoId\":\"abcdefghijk\"}}";
        reply->deliver(result.leftJustified(limit, ' '));
        QCOMPARE(backend.results().size(), 1);
        QVERIFY(backend.searchError().isEmpty());
        QVERIFY(!backend.searchRetryable());
    }

    void oversizedPlayerAndChunkedReplyRecover() {
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network, true);
        const int MiB = 1024 * 1024;
        const QByteArray visitor = "[\"Cg0000000000000000000000000000\"]";
        const QByteArray player = "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
            "\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/360\"}]}}";
        backend.playVideo("abcdefghijk", "First");
        // Missing visitor data must release the waiter even after an abort.
        auto *token = network.requests.last();
        token->announceLength(MiB + 1);
        QCOMPARE(token->error(), QNetworkReply::OperationCanceledError);
        QCOMPARE(network.requests.size(), 2);
        network.requests.last()->announceLength(4 * MiB + 1);
        QVERIFY(!backend.resolvingStream());
        QVERIFY(backend.currentVideoStreamUrl().isEmpty());
        QCOMPARE(backend.streamError(), "Could not parse video stream");

        backend.retryCurrentVideo();
        network.requests.last()->deliver(visitor);
        network.requests.last()->deliver(player);
        QCOMPARE(backend.currentQuality(), 360);
        QVERIFY(backend.streamError().isEmpty());
        backend.stopPlayback();

        backend.playVideo("12345678901", "Second");
        auto *chunked = network.requests.last();
        chunked->appendChunk(player);
        chunked->appendChunk(QByteArray(4 * MiB, ' '));
        QCOMPARE(chunked->error(), QNetworkReply::OperationCanceledError);
        QVERIFY(!backend.resolvingStream());
        QVERIFY(backend.currentVideoStreamUrl().isEmpty());
        QVERIFY(!backend.streamError().isEmpty());
        backend.retryCurrentVideo();
        network.requests.last()->deliver(visitor);
        network.requests.last()->deliver(player);
        QCOMPARE(backend.currentQuality(), 360);
        QVERIFY(backend.streamError().isEmpty());
    }

    void oversizedManifestFallsBackAndOptionalMetadataDoesNotInterruptPlayback() {
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network, true);
        backend.setSponsorBlockEnabled(true);
        backend.playVideo("abcdefghijk", "Demo");
        network.requests.last()->deliver("[\"Cg0000000000000000000000000000\"]");
        network.requests.last()->deliver("{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
            "\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/360\"}],"
            "\"hlsManifestUrl\":\"https://test.invalid/main.m3u8\"}}");
        QCOMPARE(network.requests.size(), 3);
        // A complete reply can already be finished at its first readyRead.
        // Its valid prefix must never be parsed or cached when oversized.
        const QByteArray manifest = "#EXTM3U\n#EXT-X-STREAM-INF:RESOLUTION=1280x720\nhi.m3u8\n";
        network.requests.last()->deliver(manifest.leftJustified(1024 * 1024 + 1, ' '));
        QCOMPARE(backend.currentQuality(), 360);
        QCOMPARE(backend.availableQualities(), QVariantList({360}));
        QCOMPARE(network.requests.size(), 4);
        auto *sponsor = network.requests.last();
        sponsor->announceLength(256 * 1024 + 1);
        QCOMPARE(sponsor->error(), QNetworkReply::OperationCanceledError);
        QVERIFY(backend.sponsorSegments().isEmpty());
        QVERIFY(backend.streamError().isEmpty());
        QCOMPARE(backend.currentVideoStreamUrl(), "https://test.invalid/360");
    }

    void richerManifestRetainsMuxedFallback() {
        for (const bool valid : {true, false}) {
            QTemporaryDir dir;
            PlayerNetwork network;
            Backend backend(nullptr, dir.filePath("history.json"), &network, true);
            backend.playVideo("abcdefghijk", "Demo");
            network.requests.last()->deliver("[\"Cg0000000000000000000000000000\"]");
            network.requests.last()->deliver("{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/360\"}],\"hlsManifestUrl\":\"https://test.invalid/main.m3u8\"}}");
            QCOMPARE(network.requests.size(), 3);
            network.requests.last()->deliver(valid ? "#EXTM3U\n#EXT-X-STREAM-INF:RESOLUTION=1280x720\nhigh.m3u8\n" : "bad");
            QCOMPARE(backend.currentQuality(), valid ? 720 : 360);
            QVERIFY(backend.streamError().isEmpty());
            if (valid) {
                QCOMPARE(backend.availableQualities(), QVariantList({720, 360}));
                backend.setPreferredQuality(360, 4);
                QCOMPARE(backend.currentQuality(), 360);
                QCOMPARE(backend.currentVideoStreamUrl(), "https://test.invalid/360");
                QCOMPARE(network.requests.size(), 3);
            }
            backend.stopPlayback();
        }
    }

    void failedStartRefreshesOnceAndEvictsBothFailedResponses() {
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network, true);
        const QByteArray player = "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
            "\"expiresInSeconds\":\"3600\",\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/low\"},"
            "{\"height\":720,\"url\":\"https://test.invalid/high\"}]}}";
        backend.playVideo("abcdefghijk", "Movie", {}, {}, 7);
        network.requests.last()->deliver("[\"Cg0000000000000000000000000000\"]");
        network.requests.last()->deliver(player);
        QCOMPARE(backend.currentQuality(), 720);
        const auto selected = backend.selectedAt();
        QVERIFY(backend.refreshFailedStart());
        QCOMPARE(network.requests.size(), 3);
        network.requests.last()->deliver(player);
        QCOMPARE(backend.currentQuality(), 360);
        QCOMPARE(backend.availableQualities(), QVariantList({720, 360}));
        QCOMPARE(backend.currentResumePosition(), 7.);
        QCOMPARE(backend.selectedAt(), selected);
        QVERIFY(!backend.refreshFailedStart());
        QCOMPARE(network.requests.size(), 3);

        backend.stopPlayback();
        backend.playVideo("abcdefghijk", "Movie");
        QCOMPARE(network.requests.size(), 4);
        QVERIFY(backend.currentVideoStreamUrl().isEmpty());
        network.requests.last()->deliver(player);
        QCOMPARE(backend.currentQuality(), 720);
        backend.setPreferredQuality(360, 8);
        QVERIFY(!backend.refreshFailedStart());
        QCOMPARE(backend.preferredQuality(), 360);
        QCOMPARE(network.requests.size(), 4);
    }

    void failedStartPrefersAnAlternativeAdvertisedSource() {
        for (const auto initial : {720, 360, 0}) {
            QTemporaryDir dir;
            PlayerNetwork network;
            Backend backend(nullptr, dir.filePath("history.json"), &network, true);
            const QByteArray player = "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
                "\"hlsManifestUrl\":\"https://test.invalid/master.m3u8\",\"formats\":[{\"height\":"
                + QByteArray::number(initial) + ",\"url\":\"https://test.invalid/direct\"}]}}";
            const QByteArray hls = "#EXTM3U\n#EXT-X-STREAM-INF:RESOLUTION=1280x720\nhigh.m3u8\n"
                                   "#EXT-X-STREAM-INF:RESOLUTION=854x480\nlow.m3u8\n";
            backend.playVideo("abcdefghijk", "Movie");
            network.requests.last()->deliver("[\"Cg0000000000000000000000000000\"]");
            network.requests.last()->deliver(player);
            if (initial != 720) network.requests.last()->deliver(hls);
            QCOMPARE(backend.currentVideoStreamUrl(), initial == 720 ? "https://test.invalid/direct" : "https://test.invalid/high.m3u8");
            QVERIFY(backend.refreshFailedStart());
            network.requests.last()->deliver(player);
            QCOMPARE(network.requests.last()->url().path(), "/master.m3u8");
            network.requests.last()->deliver(hls);
            QCOMPARE(backend.currentVideoStreamUrl(), initial == 720 ? "https://test.invalid/high.m3u8" :
                     initial == 360 ? "https://test.invalid/direct" : "https://test.invalid/low.m3u8");
            QCOMPARE(backend.preferredQuality(), 0);
            QVERIFY(!backend.refreshFailedStart());
            QCOMPARE(network.requests.size(), initial == 720 ? 4 : 5);
        }
    }

    void refreshedAudioCountsAsANewSourceAndRefusalsStop() {
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network, true);
        QByteArray player = "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
            "\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/low\"}],\"adaptiveFormats\":["
            "{\"height\":720,\"mimeType\":\"video/mp4\",\"url\":\"https://test.invalid/high\"},"
            "{\"mimeType\":\"audio/mp4\",\"url\":\"https://test.invalid/audio?a=first%2F\"}]}}";
        backend.playVideo("abcdefghijk", "Movie");
        network.requests.last()->deliver("[\"Cg0000000000000000000000000000\"]");
        network.requests.last()->deliver(player);
        QVERIFY(backend.refreshFailedStart());
        network.requests.last()->deliver(player.replace("first", "second"));
        QCOMPARE(backend.currentQuality(), 720);
        QCOMPARE(backend.currentAudioStreamUrl(), "https://test.invalid/audio?a=second%2F");
        backend.playVideo("12345678901", "Restricted");
        network.requests.last()->deliver(player);
        QVERIFY(backend.refreshFailedStart());
        network.requests.last()->deliver("{\"playabilityStatus\":{\"status\":\"LOGIN_REQUIRED\"}}");
        QVERIFY(!backend.streamError().isEmpty());
        QVERIFY(backend.currentVideoStreamUrl().isEmpty());
        QVERIFY(!backend.refreshFailedStart());
        QCOMPARE(network.requests.size(), 5);
    }

    void secureConnectionFailureAndRetry() {
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network, true);
        const QString secure = "Can't connect securely to YouTube. Check your network.";
        backend.searchYouTube("test");
        network.requests.last()->tlsFailure();
        QCOMPARE(backend.searchError(), secure);
        QVERIFY(backend.searchRetryable());
        backend.retrySearch();
        network.requests.last()->deliver("{\"videoRenderer\":{\"videoId\":\"abcdefghijk\"}}");
        QVERIFY(backend.searchError().isEmpty());
        QCOMPARE(backend.results().size(), 1);

        const auto retry = [&] {
            backend.retryCurrentVideo();
            network.requests.last()->deliver("[\"Cg0000000000000000000000000000\"]");
        };
        backend.playVideo("abcdefghijk", "Movie");
        network.requests.last()->deliver("[\"Cg0000000000000000000000000000\"]");
        network.requests.last()->tlsFailure();
        QCOMPARE(backend.streamError(), secure);
        QVERIFY(!backend.resolvingStream());
        retry();
        network.requests.last()->httpError(403);
        QCOMPARE(backend.streamError(), "The video service denied access (403).");
        QVERIFY(backend.streamRefused());
        retry();
        network.requests.last()->deliver({});
        QCOMPARE(backend.streamError(), "Could not parse video stream");
        retry();
        network.requests.last()->deliver("{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
            "\"hlsManifestUrl\":\"https://test.invalid/master.m3u8\"}}");
        QCOMPARE(network.requests.last()->url().path(), "/master.m3u8");
        network.requests.last()->tlsFailure();
        QCOMPARE(backend.streamError(), "Can't connect securely to the video server. Check your network.");
        retry();
        network.requests.last()->deliver("{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
            "\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/low\"}],"
            "\"hlsManifestUrl\":\"https://test.invalid/master.m3u8\"}}");
        QCOMPARE(network.requests.last()->url().path(), "/master.m3u8");
        network.requests.last()->tlsFailure();
        QCOMPARE(backend.currentQuality(), 360);
        QVERIFY(backend.streamError().isEmpty());
    }

    void manifestRefusalsDoNotFallBackToDirectMedia() {
        for (const int status : {401, 403, 429, 451, 503}) {
            QTemporaryDir dir;
            PlayerNetwork network;
            Backend backend(nullptr, dir.filePath("history.json"), &network, true);
            backend.playVideo("abcdefghijk", "Movie");
            network.requests.last()->deliver("[\"Cg0000000000000000000000000000\"]");
            network.requests.last()->deliver("{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
                "\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/low\"}],"
                "\"hlsManifestUrl\":\"https://test.invalid/master.m3u8\"}}");
            network.requests.last()->httpError(status);
            if (status == 503) {
                QCOMPARE(backend.currentQuality(), 360);
                QVERIFY(backend.streamError().isEmpty());
            } else {
                QVERIFY(backend.currentVideoStreamUrl().isEmpty());
                QVERIFY(!backend.streamError().isEmpty());
                QVERIFY(!backend.refreshFailedStart());
            }
            QCOMPARE(network.requests.size(), 3);
        }
    }

    void unusableManifestIsNotCachedForTheNextSelection() {
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network, true);
        const QByteArray player = "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
            "\"expiresInSeconds\":3600,\"hlsManifestUrl\":\"https://test.invalid/master.m3u8\"}}";
        backend.playVideo("abcdefghijk", "Movie");
        network.requests.last()->deliver("[\"Cg0000000000000000000000000000\"]");
        for (const int status : {0, 503, 403}) {
            network.requests.last()->deliver(player);
            if (status) network.requests.last()->httpError(status);
            else network.requests.last()->deliver("malformed");
            QVERIFY(!backend.streamError().isEmpty());
            QVERIFY(!backend.refreshFailedStart());
            backend.stopPlayback();
            backend.playVideo("abcdefghijk", "Movie");
            QVERIFY(backend.resolvingStream());
            QVERIFY(network.requests.last()->url().path().endsWith("/player"));
        }
        network.requests.last()->deliver(player);
        network.requests.last()->deliver("#EXTM3U\n#EXT-X-STREAM-INF:RESOLUTION=1280x720\nhigh.m3u8\n");
        QCOMPARE(backend.currentQuality(), 720);
        QCOMPARE(network.requests.size(), 9);
    }

    void qualityOverrideIsPerVideo() {
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network);
        backend.setSponsorBlockEnabled(false);
        backend.playVideo("abcdefghijk", "First");
        network.requests.last()->deliver(R"(["Cg0000000000000000000000000000"])");
        const QByteArray tracks = "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/low\"},{\"height\":720,\"url\":\"https://test.invalid/high\"}]}}";
        network.requests.last()->deliver(tracks);
        QCOMPARE(backend.currentQuality(), 720);
        backend.setPreferredQuality(360, 2.);
        QCOMPARE(backend.currentQuality(), 360);
        backend.stopPlayback();
        backend.playVideo("12345678901", "Second");
        network.requests.last()->deliver(QByteArray(tracks).replace("360","480"));
        QVERIFY(backend.streamError().isEmpty());
        QCOMPARE(backend.preferredQuality(), 0);
        QCOMPARE(backend.currentQuality(), 720);
    }

    void metadataRefusalsStopAtTheFailedRequest() {
        for (const auto code : {401, 403, 407, 429, 451}) {
            for (const auto stage : {0, 1, 2}) {
                QTemporaryDir dir;
                PlayerNetwork network;
                Backend backend(nullptr, dir.filePath("history.json"), &network, true);
                backend.playVideo("abcdefghijk", "Movie");
                if (stage >= 1) network.requests.last()->deliver(R"(["Cg0000000000000000000000000000"])");
                if (stage == 2) network.requests.last()->deliver("{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
                    "\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/low\"}],"
                    "\"hlsManifestUrl\":\"https://test.invalid/master.m3u8\"}}");
                network.requests.last()->httpError(code);
                QCOMPARE(network.requests.size(), stage + 1);
                QVERIFY(backend.streamRefused());
                QVERIFY(backend.streamError().contains(QString::number(code)));
                QVERIFY(!backend.resolvingStream());
                QVERIFY(backend.currentVideoStreamUrl().isEmpty());
                QVERIFY(!backend.m_playerRetry.isActive());
                backend.stopPlayback();
                QVERIFY(!backend.streamRefused());
            }
        }
        // The launch-time visitor request finished before the user selected anything.
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network, true);
        backend.requestVisitorData();
        network.requests.last()->httpError(429);
        QVERIFY(backend.streamError().isEmpty());
        backend.playVideo("abcdefghijk", "Denied");
        QCOMPARE(network.requests.size(), 1);
        QVERIFY(backend.streamRefused());
        backend.retryCurrentVideo();
        QCOMPARE(network.requests.size(), 2);
        network.requests.last()->tlsFailure();
        QCOMPARE(network.requests.size(), 2);
        QVERIFY(!backend.streamRefused());
        QVERIFY(backend.streamError().contains("securely"));
        QVERIFY(!backend.m_playerRetry.isActive());
    }

    void transientPlayerFailureHasOneCancellableRetry() {
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network, true);
        const QByteArray response = "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
            "\"formats\":[{\"height\":720,\"url\":\"https://test.invalid/movie\"}]}}";
        backend.playVideo("abcdefghijk", "Transient", {}, {}, 19);
        const auto start = backend.selectedAt();
        network.requests.last()->deliver(R"(["Cg0000000000000000000000000000"])");
        network.requests.last()->disconnected();
        QCOMPARE(network.requests.size(), 2);
        QVERIFY(backend.resolvingStream() && backend.streamError().isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(network.requests.size(), 3, 2000);
        QVERIFY(network.requests.last()->url().path().endsWith("/player"));
        network.requests.last()->deliver(response);
        QCOMPARE(backend.currentQuality(), 720);
        QCOMPARE(backend.currentResumePosition(), 19.);
        QCOMPARE(backend.selectedAt(), start);
        QVERIFY(!backend.refreshFailedStart());
        QCOMPARE(network.requests.size(), 3);

        backend.playVideo("12345678901", "Outage");
        network.requests.last()->httpError(503);
        QTRY_COMPARE_WITH_TIMEOUT(network.requests.size(), 5, 2000);
        network.requests.last()->httpError(503);
        QVERIFY(!backend.resolvingStream() && backend.streamError().contains("503"));
        QVERIFY(!backend.m_playerRetry.isActive());
        backend.playVideo("12345678901", "Retry later");
        network.requests.last()->httpError(503, true);
        QVERIFY(!backend.resolvingStream() && !backend.m_playerRetry.isActive());
        backend.playVideo("12345678901", "Cancelled");
        network.requests.last()->disconnected();
        QVERIFY(backend.m_playerRetry.isActive());
        backend.stopPlayback();
        QVERIFY(!backend.m_playerRetry.isActive());
        backend.playVideo("12345678901", "Replaced");
        network.requests.last()->httpError(502);
        QVERIFY(backend.m_playerRetry.isActive());
        backend.playVideo("abcdefghijk", "Replacement");
        QVERIFY(!backend.m_playerRetry.isActive());
        network.requests.last()->deliver(response);
        QCOMPARE(backend.currentQuality(), 720);
        QCOMPARE(network.requests.size(), 9);
    }

    void retryDiscardsTracksFromThePreviousVisitor() {
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network, true);
        const QByteArray player = "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
            "\"expiresInSeconds\":3600,\"hlsManifestUrl\":\"https://test.invalid/master.m3u8\"}}";
        const QByteArray manifest = "#EXTM3U\n#EXT-X-STREAM-INF:RESOLUTION=1280x720\nhigh.m3u8\n";
        backend.playVideo("abcdefghijk", "First");
        network.requests.last()->deliver(R"(["Cg0000000000000000000000000000"])");
        network.requests.last()->deliver(player);
        network.requests.last()->deliver(manifest);
        QCOMPARE(backend.currentQuality(), 720);
        backend.stopPlayback();
        backend.playVideo("abcdefghijk", "Same session");
        QCOMPARE(backend.currentQuality(), 720);
        QCOMPARE(network.requests.size(), 3);

        backend.playVideo("12345678901", "Second");
        network.requests.last()->tlsFailure();
        QVERIFY(!backend.streamError().isEmpty());
        backend.retryCurrentVideo();
        network.requests.last()->deliver(R"(["Cg1111111111111111111111111111"])");
        network.requests.last()->deliver(player);
        network.requests.last()->deliver(manifest);
        QCOMPARE(backend.currentQuality(), 720);
        backend.playVideo("abcdefghijk", "New session");
        QVERIFY(backend.resolvingStream());
        QCOMPARE(network.requests.size(), 8);
        QVERIFY(network.requests.last()->url().path().endsWith("/player"));
        network.requests.last()->deliver(player);
        QCOMPARE(network.requests.last()->url().path(), "/master.m3u8");
        network.requests.last()->deliver(QByteArray(manifest).replace("high", "fresh"));
        QCOMPARE(backend.currentVideoStreamUrl(), "https://test.invalid/fresh.m3u8");
    }

    void shortLivedStreamsAreResolvedAgain() {
        const QByteArray player = "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"expiresInSeconds\":\"12\",\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/movie\"}]}}";
        QCOMPARE(InnerTube::parsePlayerJson(player, 720).expiresInSeconds, 12);
        QCOMPARE(InnerTube::parsePlayerJson(QByteArray(player).replace("12","oops"), 720).expiresInSeconds, 0);
        QCOMPARE(InnerTube::parsePlayerJson(QByteArray(player).replace("\"12\"","3600"), 720).expiresInSeconds, 3600);
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network);
        backend.setSponsorBlockEnabled(false);
        const auto url = QStringLiteral("https://www.youtube.com/watch?v=abcdefghijk");
        backend.playVideo(url, "Movie");
        QCOMPARE(network.requests.size(), 1);
        network.requests.last()->deliver(R"(["Cg0000000000000000000000000000"])");
        QCOMPARE(network.requests.size(), 2);
        network.requests.last()->deliver(player);
        QCOMPARE(backend.currentQuality(), 360);
        backend.setPreferredQuality(360, 15);
        QCOMPARE(network.requests.size(), 3);
        QVERIFY(backend.resolvingStream());
        network.requests.last()->deliver(QByteArray(player).replace("12","7200"));
        QCOMPARE(backend.currentResumePosition(), 15.);
        backend.stopPlayback();
        backend.playVideo(url, "Movie");
        QCOMPARE(network.requests.size(), 3);
        QCOMPARE(backend.currentQuality(), 360);
        backend.stopPlayback();
    }

    void signedTracksCanExpireBeforeThePlayerResponse() {
        const auto now = QDateTime::currentSecsSinceEpoch();
        for (const bool hls : {false, true}) {
            for (const qint64 ttl : {-30, 18, 660}) {
                QTemporaryDir dir;
                PlayerNetwork network;
                Backend backend(nullptr, dir.filePath("history.json"), &network);
                backend.setSponsorBlockEnabled(false);
                backend.playVideo("abcdefghijk", "Signed movie");
                network.requests.last()->deliver(R"(["Cg0000000000000000000000000000"])");
                const auto expiry = QByteArray::number(now + ttl);
                const QByteArray tracks = hls ? QByteArray("\"hlsManifestUrl\":\"https://test.invalid/master.m3u8\"")
                    : "\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/clip?x=1&expire=" + expiry + "&y=2\"}]";
                network.requests.last()->deliver("{\"playabilityStatus\":{\"status\":\"OK\"},"
                     "\"streamingData\":{\"expiresInSeconds\":3600," + tracks + "}}");
                if (hls) {
                    QCOMPARE(network.requests.last()->url().path(), "/master.m3u8");
                    network.requests.last()->deliver("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1000000,RESOLUTION=1280x720\n"
                                                     "expire/" + expiry + "/variant.m3u8\n");
                }
                QVERIFY(backend.currentVideoStreamUrl().contains(QString::fromLatin1(expiry)));
                const auto count = network.requests.size();
                backend.stopPlayback();
                backend.playVideo("abcdefghijk", "Manual replay");
                QCOMPARE(network.requests.size(), count + (ttl < 30 ? 1 : 0));
                QCOMPARE(backend.resolvingStream(), ttl < 30);
                backend.stopPlayback();
            }
        }
    }

    void expiredQualityRefreshesBeforeReplacement() {
        const auto expiry = QByteArray::number(QDateTime::currentSecsSinceEpoch() - 60);
        for (const bool hls : {false, true}) {
            QTemporaryDir dir;
            PlayerNetwork network;
            Backend backend(nullptr, dir.filePath("history.json"), &network);
            backend.setSponsorBlockEnabled(false);
            QSignalSpy ready(&backend, &Backend::streamReady);
            backend.playVideo("abcdefghijk", "Movie");
            network.requests.last()->deliver(R"(["Cg0000000000000000000000000000"])");
            const QByteArray tracks = hls ? QByteArray("\"hlsManifestUrl\":\"https://test.invalid/master.m3u8\"")
                : "\"formats\":[{\"height\":720,\"url\":\"https://test.invalid/high\"},"
                  "{\"height\":360,\"url\":\"https://test.invalid/low?expire=" + expiry + "\"}]";
            network.requests.last()->deliver("{\"playabilityStatus\":{\"status\":\"OK\"},"
                "\"streamingData\":{\"expiresInSeconds\":3600," + tracks + "}}");
            if (hls)
                network.requests.last()->deliver("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1000000,RESOLUTION=1280x720\nhigh\n"
                    "#EXT-X-STREAM-INF:BANDWIDTH=400000,RESOLUTION=640x360\nlow?expire=" + expiry + "\n");
            QCOMPARE(backend.currentQuality(), 720);
            const auto count = network.requests.size();
            backend.setPreferredQuality(360, 15);
            QCOMPARE(ready.size(), 1);
            QCOMPARE(network.requests.size(), count + 1);
            QVERIFY(network.requests.last()->url().path().endsWith("/player"));
            network.requests.last()->deliver("{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
                "\"expiresInSeconds\":12,\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/fresh\"}]}}");
            QCOMPARE(ready.size(), 2);
            QCOMPARE(backend.currentVideoStreamUrl(), "https://test.invalid/fresh");
            QCOMPARE(backend.currentResumePosition(), 15.);
        }
    }

    void playReusesVisitorAndResolvesRelativeHlsTracks() {
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network);
        backend.setSponsorBlockEnabled(false);

        // Fetch the visitor token, then leave the first selection before it arrives.
        backend.playVideo("abcdefghijk", "First");
        backend.stopPlayback();
        QCOMPARE(network.requests.size(), 1);
        network.requests.first()->deliver("[\"Cg0000000000000000000000000000\"]");

        const QString url = "https://www.youtube.com/watch?v=12345678901";
        QCOMPARE(network.requests.size(), 1);
        backend.playVideo(url, "Next");
        QCOMPARE(network.requests.size(), 2);
        QVERIFY(backend.resolvingStream());
        network.requests.last()->deliver("{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"hlsManifestUrl\":\"https://media.example/track/master.m3u8\"}}");
        QCOMPARE(network.requests.size(), 3);
        network.requests.last()->deliver(
            "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aac\",DEFAULT=YES,URI=\"../audio.m3u8\"\n"
            "#EXT-X-STREAM-INF:RESOLUTION=854x480,AUDIO=\"aac\",BANDWIDTH=400000\nlow.m3u8\n"
            "#EXT-X-STREAM-INF:RESOLUTION=1280x720,AUDIO=\"aac\",BANDWIDTH=900000\nhi.m3u8?sig=A%2FB\n");
        QVERIFY(!backend.resolvingStream());
        backend.setPreferredQuality(720);
        QCOMPARE(backend.currentVideoStreamUrl(), QString("https://media.example/track/hi.m3u8?sig=A%2FB"));
        QCOMPARE(backend.currentAudioStreamUrl(), QString("https://media.example/audio.m3u8"));
        backend.setPreferredQuality(480);
        QCOMPARE(backend.currentVideoStreamUrl(), QString("https://media.example/track/low.m3u8"));
        QCOMPARE(network.requests.size(), 3);
        const auto bad = InnerTube::parseHlsManifest(
            "#EXTM3U\n#EXT-X-STREAM-INF:RESOLUTION=854x480\nfile:///dummy\n", 480, {}, QUrl("https://media.example/"));
        QVERIFY(!bad.ok());
    }

    void modeChangeWaitsForSuccessfulMakaseAndSkipsRelaunch() {
        QTemporaryDir dir;
        Backend backend(nullptr, dir.filePath("history.json"));
        const QString exe = dir.filePath("makase");
        QVERIFY(write(exe, "#!/bin/sh\n[ \"$*\" = 'mode tv --apply --no-launch' ]\n"));
        QVERIFY(QFile::setPermissions(exe, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto path = qgetenv("PATH");
        qputenv("PATH", dir.path().toUtf8() + ":" + path);
        backend.switchMakaseMode("tv");
        qputenv("PATH", path);
        QTRY_VERIFY(backend.tvMode());
        QCOMPARE(backend.makaseMode(), QString("tv"));
        qputenv("PATH", dir.path().toUtf8() + ":" + path);
        backend.switchMakaseMode("focus");
        qputenv("PATH", path);
        QTRY_VERIFY(backend.statusMessage().contains("focus"));
        QCOMPARE(backend.makaseMode(), QString("tv"));
        QVERIFY(backend.tvMode());
    }

    void frameTimingAppliesOnlyToMeasuredDecoderAndRates() {
        for (double fps : {24000. / 1001, 24., 25., 30000. / 1001, 30.}) {
            QVERIFY(device::shortRenderWait(fps, "vaapi-copy"));
            for (auto decoder : {"", "no", "vaapi", "vulkan", "drm"})
                QVERIFY(!device::shortRenderWait(fps, decoder));
        }
        for (double fps : {-1., 0., 12., 48., 50., 60000. / 1001, 60., 120.})
            QVERIFY(!device::shortRenderWait(fps, "vaapi-copy"));
    }

    void procMemoryAndSiriReports() {
        QCOMPARE(device::memoryMiB("MemTotal:    2097152 kB\nMemFree: 34 kB"), 2048);
        QCOMPARE(device::memoryMiB("MemFree: 99 kB"), 0);
        QVERIFY(device::j42d("Apple TV HD"));
        QVERIFY(device::j42d("AppleTV5,3"));
        QVERIFY(device::j42d(QByteArray("apple,t7000\0apple,j42d\0", 23)));
        QVERIFY(!device::j42d("AppleTV6,2"));
        QVERIFY(!device::j42d("XPS 13"));
        const auto height = qgetenv("STREAMHUB_MAX_HEIGHT");
        qputenv("STREAMHUB_MAX_HEIGHT", "360");
        const int constrained = device::height(720);
        if (height.isNull()) qunsetenv("STREAMHUB_MAX_HEIGHT");
        else qputenv("STREAMHUB_MAX_HEIGHT", height);
        QCOMPARE(constrained, 360);
        const uint8_t touch[] = {0xfc, 1, 0x80, 0x32, 0, 0, 0, 0xf0, 0x0f, 1, 0, 0, 0, 3};
        QCOMPARE(gen1::buttons(touch[2]), 32);
        QCOMPARE(gen1::x(touch), -2);
        QCOMPARE(gen1::y(touch), -2);
        QVERIFY(gen1::down(touch[13]));
        QVERIFY(!gen1::down(7));
        QVERIFY(!gen1::down(0));
    }

    void zeroIdHogNeedsThePinnedRemoteOrTheBluezFallback() {
        constexpr char pin[] = "01:23:45:67:89:AB";
        constexpr char peer[] = "01:23:45:67:89:ab";
        constexpr char other[] = "01:23:45:67:89:ac";
        constexpr char fallback[] = "bluez-hog-device";
        constexpr uint8_t remote[] = {0x85, 0xfc, 0x81, 2, 0x85, 0xf0, 0xb1, 2};
        constexpr uint8_t mouse[] = {0x85, 1, 0x81, 2, 0x85, 2, 0xb1, 2};
        QVERIFY(gen1::matchesHogRemote("Siri Remote", pin, peer, remote, sizeof remote));
        QVERIFY(gen1::matchesHogRemote(fallback, pin, peer, remote, sizeof remote));
        QVERIFY(gen1::matchesHogRemote(fallback, nullptr, nullptr, remote, sizeof remote));
        QVERIFY(!gen1::matchesHogRemote("Siri Remote", nullptr, peer, remote, sizeof remote));
        QVERIFY(!gen1::matchesHogRemote("Siri Remote", "", peer, remote, sizeof remote));
        QVERIFY(!gen1::matchesHogRemote("Siri Remote", pin, other, remote, sizeof remote));
        QVERIFY(!gen1::matchesHogRemote(fallback, pin, other, remote, sizeof remote));
        QVERIFY(!gen1::matchesHogRemote("Siri Remote", pin, nullptr, remote, sizeof remote));
        QVERIFY(!gen1::matchesHogRemote("Siri Remote", "x", "x", remote, sizeof remote));
        QVERIFY(!gen1::matchesHogRemote("Siri Remote", pin, peer, mouse, sizeof mouse));
        QVERIFY(!gen1::matchesHogRemote("Siri Remote", pin, peer, remote, sizeof remote - 1));
    }

    void defaultAudioLookupDoesNotBlock() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString pactl = dir.filePath("pactl");
        QVERIFY(write(pactl, "#!/bin/sh\nif [ \"$1\" = get-default-sink ]; then sleep 0.4; echo bluez_test; "
                             "else echo '[{\"name\":\"bluez_test\"}]'; fi\n"));
        QVERIFY(QFile::setPermissions(pactl, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Backend backend(nullptr, profile.filePath("history.json"));
        const auto path = qgetenv("PATH");
        qputenv("PATH", dir.path().toUtf8() + ":" + path);
        backend.refreshControlCenter();
        qputenv("PATH", path);
        QElapsedTimer timer;
        timer.start();
        QTest::qWait(80);
        QVERIFY(timer.elapsed() < 350);
        QTRY_COMPARE(backend.audioSinks().size(), 1);
        QVERIFY(backend.audioSinks().first().toMap().value("active").toBool());
    }

    void audioRefreshCoalescesAndRecovers() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto client = dir.filePath("pactl");
        QVERIFY(write(client, R"SH(#!/bin/sh
root=${0%/*}
echo "$1" >> "$root/calls"
if [ -e "$root/wait" ]; then exec /bin/sleep 15; fi
if [ -e "$root/offline" ]; then exit 1; fi
case "$1" in
  get-default-sink) /bin/sleep 0.06; if [ -e "$root/selected" ]; then echo bluez_test; else echo wired; fi ;;
  set-default-sink) [ "$2" = bluez_test ] || exit 1; echo yes > "$root/selected" ;;
  *) echo '[{"name":"auto_null"},{"name":"wired"},{"name":"bluez_test","description":"Test headset"}]' ;;
esac
)SH"));
        QVERIFY(QFile::setPermissions(client, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto path = qgetenv("PATH");
        const auto restore = qScopeGuard([&] { qputenv("PATH", path); });
        qputenv("PATH", dir.path().toUtf8());
        Backend backend(nullptr, dir.filePath("history.json"));
        for (int i = 0; i < 20; ++i) backend.refreshControlCenter();
        QVERIFY(backend.audioBusy());
        QTRY_VERIFY(!backend.audioBusy());
        QCOMPARE(lines(dir.filePath("calls")), 2);
        QCOMPARE(backend.audioSinks().size(), 2);
        QVERIFY(backend.audioSinks().first().toMap()["active"].toBool());
        QVERIFY(backend.audioSinks().last().toMap()["bluetooth"].toBool());
        for (const auto &invalid : {"auto_null", "wired", "unknown"}) backend.setAudioSink(invalid);
        QVERIFY(!backend.audioBusy());
        backend.setAudioSink("bluez_test");
        QVERIFY(backend.audioBusy());
        backend.refreshControlCenter();
        QTRY_VERIFY(!backend.audioBusy());
        QCOMPARE(lines(dir.filePath("calls")), 5);
        QVERIFY(backend.audioSinks().last().toMap()["active"].toBool());
        backend.setAudioSink("wired");
        QTRY_VERIFY(!backend.audioBusy());
        QVERIFY(!backend.audioError().isEmpty());
        QVERIFY(backend.audioSinks().last().toMap()["active"].toBool());
        QVERIFY(write(dir.filePath("offline"), "offline"));
        backend.refreshControlCenter();
        QTRY_VERIFY(!backend.audioBusy());
        QVERIFY(backend.audioSinks().isEmpty());
        QVERIFY(!backend.audioError().isEmpty());
        QVERIFY(QFile::remove(dir.filePath("offline")));
        backend.refreshControlCenter();
        QTRY_VERIFY(!backend.audioBusy());
        QVERIFY(backend.audioError().isEmpty());
        QCOMPARE(backend.audioSinks().size(), 2);
        QVERIFY(write(dir.filePath("wait"), "wait"));
        QTest::failOnWarning(QRegularExpression("QProcess: Destroyed while process.*"));
        backend.refreshControlCenter();
        QVERIFY(backend.audioBusy());
        // The backend goes out of scope with two outstanding probes.
    }

    void tvPrefersAvcWhenQualityIsAutomatic() {
        QByteArray tracks = "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"adaptiveFormats\":[\n"
            "            {\"height\":720,\"mimeType\":\"video/webm; vp9\",\"url\":\"https://test.invalid/vp9\"},\n"
            "            {\"height\":480,\"mimeType\":\"video/mp4; avc1\",\"url\":\"https://test.invalid/avc\"}\n"
            "        ]}}";
        QCOMPARE(InnerTube::parsePlayerJson(tracks, 720).selectedHeight, 720);
        QCOMPARE(InnerTube::parsePlayerJson(tracks, 720, true).selectedHeight, 480);
        QCOMPARE(InnerTube::parsePlayerJson(tracks.replace("480","360"), 720, true).selectedHeight, 720);
        const auto master = QByteArray("#EXTM3U\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=900000,RESOLUTION=854x480,CODECS=\"avc1.4d401f\"\n"
            "https://test.invalid/v480\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=1500000,RESOLUTION=1280x720,CODECS=\"av01.0.05M.08\"\n"
            "https://test.invalid/v720\n");
        QCOMPARE(InnerTube::parseHlsManifest(master, 720).selectedHeight, 720);
        QCOMPARE(InnerTube::parseHlsManifest(master, 720, {}, {}, true).selectedHeight, 480);
    }

    void muxedTracksKeepAudioAndReportActualQuality() {
        const auto tracks = QByteArray(
            "{"
            "\"playabilityStatus\":{\"status\":\"OK\"},"
            "\"streamingData\":{"
            "\"adaptiveFormats\":[{\"height\":720,\"mimeType\":\"video/mp4; avc1\",\"url\":\"https://test.invalid/silent\"}],"
            "\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/muxed360\"},"
            "{\"height\":480,\"url\":\"https://test.invalid/muxed480\"}]"
            "}"
            "}");
        const auto low = InnerTube::parsePlayerJson(tracks, 360, true);
        QCOMPARE(low.selectedHeight, 360);
        QCOMPARE(low.availableHeights, QList<int>({480, 360}));
        const auto best = InnerTube::parsePlayerJson(tracks, 720, true);
        QCOMPARE(best.selectedHeight, 480);
        QCOMPARE(best.videoUrl, "https://test.invalid/muxed480");
        QVERIFY(best.audioUrl.isEmpty());
    }

    void hlsDoesNotMixUnrelatedAudioOrLocalTracks() {
        const auto master = QByteArray("#EXTM3U\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"dubs\",DEFAULT=YES,URI=\"dub.m3u8\"\n"
            "#EXT-X-STREAM-INF:RESOLUTION=854x480,CODECS=\"avc1,mp4a\"\n"
            "muxed.m3u8\n"
            "#EXT-X-STREAM-INF:RESOLUTION=1280x720,CODECS=\"avc1\",AUDIO=\"dubs\"\n"
            "file:///ignored\n");
        const auto stream = InnerTube::parseHlsManifest(master, 720, {}, QUrl("https://test.invalid/"));
        QVERIFY(stream.ok());
        QCOMPARE(stream.videoUrl, "https://test.invalid/muxed.m3u8");
        QVERIFY(stream.audioUrl.isEmpty());
        QCOMPARE(stream.availableHeights, QList<int>({480}));
    }

    void audioFollowsTheSelectedStreamAndDefaultLanguage() {
        const auto json = QByteArray(
            "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
            "\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/v360\"}],"
            "\"adaptiveFormats\":["
            "{\"height\":480,\"mimeType\":\"video/mp4; avc1\",\"url\":\"https://test.invalid/v480\"},"
            "{\"height\":720,\"mimeType\":\"video/mp4; avc1\",\"url\":\"https://test.invalid/v720\"},"
            "{\"height\":1080,\"mimeType\":\"video/mp4; avc1\",\"url\":\"https://test.invalid/v1080\"},"
            "{\"mimeType\":\"audio/mp4\",\"bitrate\":64000,\"url\":\"https://test.invalid/default\","
            "\"audioTrack\":{\"audioIsDefault\":true}},"
            "{\"mimeType\":\"audio/mp4\",\"bitrate\":128000,\"url\":\"https://test.invalid/dub\","
            "\"audioTrack\":{\"audioIsDefault\":false}}]}}");
        for (int height : {360, 480, 720, 1080}) {
            const auto stream = InnerTube::parsePlayerJson(json, height);
            QCOMPARE(stream.selectedHeight, height);
            QCOMPARE(stream.availableHeights, QList<int>({1080, 720, 480, 360}));
            QCOMPARE(stream.videoUrl, QString("https://test.invalid/v%1").arg(height));
            QCOMPARE(stream.audioUrl, height == 360 ? QString() : QString("https://test.invalid/default"));
        }
    }

    void hlsSkipsBrokenAudioGroupsAndHonoursInBandDefault() {
        const auto base = QUrl("https://test.invalid/master.m3u8");
        const auto master = QByteArray("#EXTM3U\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"en\",LANGUAGE=\"en\",URI=\"dub.m3u8\"\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"en\",DEFAULT=YES\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"alt\",DEFAULT=YES,URI=\"file:///ignored\"\n"
            "#EXT-X-STREAM-INF:RESOLUTION=1280x720,AUDIO=\"en\"\n720.m3u8\n"
            "#EXT-X-STREAM-INF:RESOLUTION=1920x1080,AUDIO=\"alt\"\n1080.m3u8\n");
        const auto stream = InnerTube::parseHlsManifest(master, 1080, {}, base);
        QCOMPARE(stream.selectedHeight, 720);
        QCOMPARE(stream.availableHeights, QList<int>({720}));
        QVERIFY(stream.audioUrl.isEmpty());
        const auto fallback = InnerTube::parseHlsManifest(master, 480, {}, base);
        QCOMPARE(fallback.selectedHeight, 720);
    }

    void remoteTracksUseHttpsAndKeepSignedQueries() {
        const auto response = QByteArray(
            "{"
            "\"playabilityStatus\":{\"status\":\"OK\"},"
            "\"streamingData\":{\"formats\":["
            "{\"height\":720,\"mimeType\":\"video/mp4\",\"url\":\"file:///ignored\"},"
            "{\"height\":480,\"mimeType\":\"video/mp4\",\"url\":\"https://test.invalid/watch?a=%2F,b+c\"}],\"adaptiveFormats\":["
            "{\"mimeType\":\"audio/mp4\",\"url\":\"http://test.invalid/ignored\"}],"
            "\"hlsManifestUrl\":\"file:///ignored\"},"
            "\"captions\":{\"playerCaptionsTracklistRenderer\":{\"captionTracks\":["
            "{\"baseUrl\":\"https://test.invalid/caption?fmt=srv3&a=%2F,b+c\",\"languageCode\":\"en\"}]}}"
            "}");
        const auto stream = InnerTube::parsePlayerJson(response, 720);
        QCOMPARE(stream.videoUrl, "https://test.invalid/watch?a=%2F,b+c");
        QVERIFY(stream.audioUrl.isEmpty());
        QVERIFY(stream.hlsUrl.isEmpty());
        QCOMPARE(stream.captionUrl, "https://test.invalid/caption?fmt=vtt&a=%2F,b+c");
    }

    void videoIdentifiersAreValidatedAndFeedItemsAreUnique() {
        QVERIFY(InnerTube::extractVideoId("abcdefghij!").isEmpty());
        QVERIFY(InnerTube::extractVideoId("https://example.invalid/?v=abcdefghijk").isEmpty());
        QVERIFY(InnerTube::extractVideoId("https://www.youtube.com/watch?v=short").isEmpty());
        QCOMPARE(InnerTube::extractVideoId("https://m.youtube.com/live/abcdefghijk?t=10"), "abcdefghijk");
        const auto list = InnerTube::parseBrowseJson(
            "{\"contents\":["
            "{\"videoRenderer\":{\"videoId\":\"abcdefghijk\"}},"
            "{\"compactVideoRenderer\":{\"videoId\":\"abcdefghijk\"}},"
            "{\"videoRenderer\":{\"videoId\":\"bad\"}},"
            "{\"videoRenderer\":{\"videoId\":\"12345678901\"}}]}", 2);
        QCOMPARE(list.size(), 2);
        QCOMPARE(list.last().toMap().value("id").toString(), "12345678901");
    }

    void damagedHistoryStaysPrivate_data() {
        QTest::addColumn<QByteArray>("original");
        QTest::addColumn<int>("retained");
        QTest::newRow("empty-file") << QByteArray("") << 0;
        QTest::newRow("truncated") << QByteArray("[{") << 0;
        QTest::newRow("non-array") << QByteArray("{}") << 0;
        QTest::newRow("oversized") << QByteArray("[]").leftJustified(256 * 1024 + 1, ' ') << 0;
        QTest::newRow("no-identity") << QByteArray("[{\"title\":\"Unknown\"}]") << 0;
        QTest::newRow("invalid-position") << QByteArray("[{\"url\":\"file:///a\",\"position\":{}}]") << 0;
        QTest::newRow("mixed") << QByteArray("[{\"id\":\"abcdefghijk\",\"title\":\"Old\"},null,42,{}]") << 1;
    }

    void damagedHistoryStaysPrivate() {
        QFETCH(QByteArray, original);
        QFETCH(int, retained);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("history.json");
        QVERIFY(write(path, original));
        PlayerNetwork network;
        Backend backend(nullptr, path, &network);
        QCOMPARE(backend.history().size(), retained);
        backend.playVideo("file:///fixture.mp4", "Fixture");
        backend.recordProgress(12, 100);
        backend.recordProgress(23, 100);
        backend.stopPlayback();
        QCOMPARE(backend.history().size(), retained + 1);
        QCOMPARE(backend.history().first().toMap().value("position").toDouble(), 23.);
        QFile disk(path);
        QVERIFY(disk.open(QIODevice::ReadOnly));
        QCOMPARE(disk.readAll(), original);
    }

    void unreadableHistoryIsNotMistakenForMissing() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("history.json");
        const QByteArray original = "[{\"id\":\"abcdefghijk\",\"title\":\"Old\"}]";
        QVERIFY(write(path, original));
        QVERIFY(QFile::setPermissions(path, QFile::WriteOwner));
        PlayerNetwork network;
        Backend backend(nullptr, path, &network);
        QVERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner));
        QVERIFY(backend.history().isEmpty());
        backend.playVideo("file:///fixture.mp4", "Fixture");
        backend.recordProgress(12, 100);
        QCOMPARE(backend.history().size(), 1);
        QFile disk(path);
        QVERIFY(disk.open(QIODevice::ReadOnly));
        QCOMPARE(disk.readAll(), original);
    }

    void historyDetectsOtherWriters_data() {
        QTest::addColumn<QString>("change");
        for (auto action : {"created", "removed", "in-place", "replaced", "after-save"})
            QTest::newRow(action) << QString::fromLatin1(action);
    }

    void historyDetectsOtherWriters() {
        QFETCH(QString, change);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("history.json");
        const QByteArray original = "[{\"id\":\"abcdefghijk\",\"title\":\"Old\"}]";
        QByteArray other = "[{\"id\":\"abcdefghijk\",\"title\":\"New\"}]";
        if (change != "created") QVERIFY(write(path, original));
        PlayerNetwork network;
        Backend backend(nullptr, path, &network);
        backend.playVideo("file:///fixture.mp4", "Fixture");
        if (change == "after-save") backend.recordProgress(12, 100);
        if (change == "removed") {
            QVERIFY(QFile::remove(path));
        } else if (change == "replaced") {
            other = original; // Same bytes, different inode.
            QVERIFY(tv::writePrivate(path, other));
        } else {
            QVERIFY(write(path, other));
        }
        backend.recordProgress(23, 100);
        backend.recordProgress(34, 100);
        QCOMPARE(backend.history().first().toMap().value("position").toDouble(), 34.);
        if (change == "removed") {
            QVERIFY(!QFile::exists(path));
        } else {
            QFile disk(path);
            QVERIFY(disk.open(QIODevice::ReadOnly));
            QCOMPARE(disk.readAll(), other);
        }
    }

    void privateHistorySurvivesRepeatedCommits() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        PlayerNetwork network;
        for (auto name : {"missing.json", "empty.json", "legacy.json"}) {
            const auto path = dir.filePath(name);
            if (path.endsWith("empty.json")) QVERIFY(write(path, "[]"));
            const bool legacy = path.endsWith("legacy.json");
            if (legacy) QVERIFY(write(path, "[{\"id\":\"abcdefghijk\",\"title\":\"Old\"}]"));
            Backend backend(nullptr, path, &network);
            backend.playVideo("file:///fixture.mp4", "Fixture");
            backend.recordProgress(12, 100);
            backend.recordProgress(23, 100);
            backend.recordProgress(34, 100);
            QVERIFY(!(QFile::permissions(path) & (QFile::ReadGroup | QFile::ReadOther)));
            Backend restored(nullptr, path, &network);
            QCOMPARE(restored.history().size(), legacy ? 2 : 1);
            QCOMPARE(restored.history().first().toMap().value("position").toDouble(), 34.);
        }
    }

    void tvResumeUsesPrivateMetadataAndValidatesIds() {
        QTemporaryDir dir;
        const auto path = dir.filePath("tv/resume.json");
        const auto url = QStringLiteral("https://www.youtube.com/watch?v=abcdefghijk&list=123");
        QVariantMap eligible{{"title", "Episode one"}, {"url",url}, {"position",42}, {"duration",180}};
        QVariantMap unsafe = eligible;
        unsafe["url"] = "file:///tmp/test.mp4?v=abcdefghijk";
        QVariantMap finished = eligible;
        finished["position"] = 179;
        QVERIFY(tv::resumeEntry({unsafe, finished}).isEmpty());
        QVERIFY(tv::publish(path, {unsafe, finished, eligible}));
        QFile meta(path);
        QVERIFY(meta.open(QIODevice::ReadOnly));
        const auto data = QJsonDocument::fromJson(meta.readAll()).object();
        QCOMPARE(data.size(), 3);
        QCOMPARE(data["title"].toString(), QString("Episode one"));
        QVERIFY(!data.contains("url"));
        QVERIFY(!(meta.permissions() & (QFile::ReadGroup | QFile::ReadOther)));
        meta.close();
        QVERIFY(tv::publish(path, {finished}));
        QVERIFY(meta.open(QIODevice::ReadOnly));
        QCOMPARE(meta.readAll(), QByteArray("{}"));
        const auto hp = dir.filePath("history.json");
        QVERIFY(tv::writePrivate(hp, QJsonDocument(QJsonArray{QJsonObject::fromVariantMap(eligible)}).toJson()));
        PlayerNetwork net;
        Backend backend(nullptr, hp, &net);
        QVERIFY(backend.resumeLatest());
        QCOMPARE(backend.currentResumePosition(), 42.0);
        QCOMPARE(backend.currentUrl(), QString("https://www.youtube.com/watch?v=abcdefghijk"));
    }

    void mpvWaitsForRendererAndCancelsEarlyLoad() {
        // No window means no OpenGL render context. A premature loadfile
        // would try to initialize video or report an error on this file.
        MpvItem item;
        QVERIFY(item.mpvHandle());
        QSignalSpy errors(&item, &MpvItem::playbackError);
        item.loadDirectStream("file:///nonexistent-streamhub-test.mp4");
        QVERIFY(item.buffering());
        QVERIFY(!errors.wait(150));
        QVERIFY(item.buffering());
        item.stop();
        QVERIFY(!item.buffering());
        QCOMPARE(errors.count(), 0);
    }

    void playAndStopPlaybackUpdateState() {
        QTemporaryDir dir;
        const QString histPath = dir.filePath("history.json");
        PlayerNetwork network;
        Backend backend(nullptr, histPath, &network);
        QVERIFY(!backend.playing());
        backend.playVideo("https://www.youtube.com/watch?v=dQw4w9WgXcQ", "Test Video", "Test Channel");
        QVERIFY(backend.playing());
        QCOMPARE(backend.currentTitle(), QString("Test Video"));
        QCOMPARE(backend.currentChannel(), QString("Test Channel"));

        backend.recordProgress(45.0, 180.0);
        QCOMPARE(backend.history().size(), 1);
        QCOMPARE(backend.history().first().toMap().value("progress").toDouble(), 0.25);

        backend.stopPlayback();
        QVERIFY(!backend.playing());
        QVERIFY(backend.currentUrl().isEmpty());

        // Reloading from disk restores Continue Watching history.
        Backend reloaded(nullptr, histPath);
        QCOMPARE(reloaded.history().size(), 1);
        QCOMPARE(reloaded.history().first().toMap().value("position").toDouble(), 45.0);
    }

    void formatTimeHandlesSecondsAndHours() {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Backend backend(nullptr, profile.filePath("history.json"));
        QCOMPARE(backend.formatTime(0), QString("0:00"));
        QCOMPARE(backend.formatTime(-5), QString("0:00"));
        QCOMPARE(backend.formatTime(65), QString("1:05"));
        QCOMPARE(backend.formatTime(3661), QString("1:01:01"));
    }

    void servicesIncludeMajorPlatforms() {
        QTemporaryDir dir;
        const QString histPath = dir.filePath("history.json");
        Backend backend(nullptr, histPath);
        QCOMPARE(backend.services().size(), 6);
        QCOMPARE(backend.allServices().size(), 12);
        QCOMPARE(backend.activeServiceId(), QString("youtube"));

        // Toggling a built-in service and adding a custom service persists across reloads.
        backend.toggleService("plex");
        QCOMPARE(backend.services().size(), 7);
        QVERIFY(backend.addCustomService("Nebula", "nebula.tv"));
        QCOMPARE(backend.services().size(), 8);

        Backend reloaded(nullptr, histPath);
        QCOMPARE(reloaded.services().size(), 8);
        QCOMPARE(reloaded.allServices().size(), 13);

        const QString customId = reloaded.allServices().last().toMap().value("id").toString();
        reloaded.removeCustomService(customId);
        QCOMPARE(reloaded.services().size(), 7);

        // Themed service icons re-tint official SVGs to the active Omarchy theme.
        const QString tinted = backend.themedIcon("qrc:/icons/netflix.svg", "#7aa2f7", "#1a1b26");
        QVERIFY(tinted.startsWith("data:image/svg+xml;base64,"));
        const QByteArray decoded = QByteArray::fromBase64(tinted.mid(26).toLatin1());
        QVERIFY(decoded.contains("#7aa2f7"));
        QVERIFY(!decoded.contains("#E50914"));

        if (backend.webEngineAvailable()) {
            backend.openService("netflix");
            QCOMPARE(backend.activeServiceId(), QString("netflix"));
            QCOMPARE(backend.activeWebUrl(), QString("https://www.netflix.com"));
            backend.closeWebService();
            QCOMPARE(backend.activeServiceId(), QString("youtube"));
            QVERIFY(backend.activeWebUrl().isEmpty());
        }
    }

    void providerTransactions() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto history = root.filePath("history.json");
        const auto path = root.filePath("services.json");
        const auto entry = root.filePath("launcher-data/applications/org.omarchy.streamhub-plex.desktop");
        const auto icon = root.filePath("launcher-data/icons/hicolor/scalable/apps/org.omarchy.streamhub-plex-managed.svg");
        Backend first(nullptr, history), stale(nullptr, history);
        QVERIFY(first.setProviderApp("netflix", true));
        const auto stamp = cacheInode(path);
        QVERIFY(stamp);
        QVERIFY(!stale.setProviderApp("plex", true));
        QCOMPARE(cacheInode(path), stamp);
        QVERIFY(!QFile::exists(entry));
        QVERIFY(!QFile::exists(icon));
        QCOMPARE(stale.services().size(), 6);
        QVERIFY(!stale.providerError().isEmpty());
        stale.refreshProviderApps();
        QVERIFY(stale.providerError().isEmpty());
        QCOMPARE(stale.providerApps(), QStringList{"netflix"});
        QVERIFY(stale.setProviderApp("plex", true));
        QVERIFY(QFileInfo::exists(entry));
        QVERIFY(QFileInfo::exists(icon));
        const auto installed = cacheInode(entry);
        const auto original = cacheInode(path);
        QVERIFY(stale.setProviderApp("plex", true));
        QCOMPARE(cacheInode(entry), installed);
        QCOMPARE(cacheInode(path), original);
        // A stale removal restores both files and preserves the other
        // instance's preferences. Retry after explicitly refreshing.
        first.refreshProviderApps();
        first.setCookieBrowser("firefox");
        QVERIFY(!stale.setProviderApp("plex", false));
        QVERIFY(QFileInfo::exists(entry));
        QVERIFY(QFileInfo::exists(icon));
        stale.refreshProviderApps();
        QCOMPARE(stale.cookieBrowser(), "firefox");
        QVERIFY(stale.setProviderApp("plex", false));
        QVERIFY(QFile::exists(entry));
        const auto hidden = cacheInode(entry);
        QVERIFY(!stale.providerApps().contains("plex"));
        QVERIFY(!QFile::exists(icon));
        // A concurrent installer or account write owns the same advisory lock.
        ProviderApps launchers(history);
        bool concurrent = true;
        const auto locked = launchers.withLock([&] {
            concurrent = stale.setProviderApp("plex", true);
            return ProviderApps::Result::Ok;
        });
        QCOMPARE(locked, ProviderApps::Result::Ok);
        QVERIFY(!concurrent);
        QCOMPARE(cacheInode(entry), hidden);
        QVERIFY(!QFile::exists(icon));
        QVERIFY(stale.setProviderApp("plex", true));
        QVERIFY(!QFile::exists(history));
    }

    void preserveEditedShortcutsOnRecovery() {
        QTemporaryDir root;
        const auto history = root.filePath("history.json");
        const auto entry = root.filePath("launcher-data/applications/org.omarchy.streamhub-plex.desktop");
        const auto icon = root.filePath("launcher-data/icons/hicolor/scalable/apps/org.omarchy.streamhub-plex-managed.svg");
        Backend provider(nullptr, history);
        const auto plex = provider.allServices().at(10).toMap();
        QCOMPARE(plex.value("id").toString(), "plex");
        ProviderApps launchers(history);
        using Result = ProviderApps::Result;
        QCOMPARE(launchers.publish(plex, true, [] { return false; }), Result::ProfileFailed);
        QVERIFY(!QFileInfo::exists(entry));
        QVERIFY(!QFileInfo::exists(icon));
        const auto result = launchers.publish(plex, true, [&] {
            write(entry, "local change");
            return false;
        });
        QCOMPARE(result, Result::Recovery);
        QFile file(entry);
        QVERIFY(file.open(QFile::ReadOnly));
        QCOMPARE(file.readAll(), "local change");
        QVERIFY(!QFile::exists(icon));
        QVERIFY(!provider.setProviderApp("plex", true));
        QVERIFY(!QFile::exists(root.filePath("services.json")));
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        if (unixSocketsBlocked()) QSKIP("The OS denies AF_UNIX sockets required by the mock compositor");
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        if (unixSocketsBlocked()) QSKIP("The OS denies AF_UNIX sockets required by the mock compositor");
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void remoteSearchScopesTextToTheActiveSession() {
        QTemporaryDir dir;
        PlayerNetwork network;
        Backend backend(nullptr, dir.filePath("history.json"), &network);
        QObject host;
        TvActivationAdaptor tv(&host, &backend, QDBusConnection("isolated-remote-test"));
        QSignalSpy editing(&backend, &Backend::remoteEditing);
        QSignalSpy typed(&backend, &Backend::remoteSearchText);
        const auto phone = QDBusMessage::createMethodCall(":1.2", "/", "test.remote", "Insert");
        const auto laptop = QDBusMessage::createMethodCall(":1.3", "/", "test.remote", "Insert");
        const QString draft = QStringLiteral("Café ☕ 🎬 | 20% & 'quotes'!?");
        backend.setTvMode(true);
        QCOMPARE(tv.searchSession(), 0u);
        QVERIFY(!tv.RemoteEditing(0, true, phone));
        backend.setSearchActive(true);
        const auto session = tv.searchSession();
        QVERIFY(session);
        QVERIFY(!tv.SearchText(session, draft, true, phone));
        QVERIFY(tv.RemoteEditing(session, true, phone));
        QVERIFY(tv.RemoteEditing(session, true, phone));
        QCOMPARE(editing.size(), 1);
        QVERIFY(editing.first().first().toBool());
        QVERIFY(!tv.SearchText(session, draft, true, laptop));
        QVERIFY(!tv.SearchText(session, " \t", true, phone));
        QVERIFY(!tv.SearchText(session, "   ", true, phone));
        QVERIFY(!tv.SearchText(session, "new\nline", false, phone));
        QVERIFY(!tv.SearchText(session, QStringLiteral("x\u2028y"), false, phone));
        QVERIFY(!tv.SearchText(session, QString(193, 'x'), false, phone));
        QVERIFY(!tv.SearchText(session, QString(1, QChar(0xd800)), false, phone));
        QVERIFY(typed.isEmpty());
        QVERIFY(tv.RemoteEditing(session, true, laptop));
        QVERIFY(tv.SearchText(session, draft, false, phone));
        QVERIFY(!tv.SearchText(session, draft, true, phone)); // consumed, never replay
        QCOMPARE(typed.size(), 1);
        QCOMPARE(typed.first().at(0).toString(), draft);
        QVERIFY(!typed.first().at(1).toBool());
        QCOMPARE(editing.size(), 1); // laptop is still editing
        QVERIFY(tv.RemoteEditing(session, false, laptop));
        QCOMPARE(editing.size(), 2);
        QVERIFY(!editing.last().first().toBool());
        QVERIFY(tv.RemoteEditing(session, true, laptop));
        backend.setSearchActive(false);
        QCOMPARE(tv.searchSession(), 0u);
        QVERIFY(!tv.SearchText(session, draft, true, laptop));
        backend.setSearchActive(true);
        const auto fresh = tv.searchSession();
        QVERIFY(fresh && fresh != session);
        QVERIFY(!tv.RemoteEditing(session, true, laptop));
        QVERIFY(tv.RemoteEditing(fresh, true, laptop));
        QVERIFY(!tv.SearchText(session, draft, true, laptop));
        QVERIFY(tv.SearchText(fresh, draft, true, laptop));
        QCOMPARE(typed.size(), 2);
        QVERIFY(typed.last().at(1).toBool());
        backend.setTvMode(false);
        QCOMPARE(tv.searchSession(), 0u);
        QVERIFY(!tv.RemoteEditing(fresh, true, phone));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, dir.filePath("history.json"));

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *status = item(window->contentItem(), "statusLabel");
        QVERIFY(status);

        auto *searchField = item(window->contentItem(), "searchField");
        QVERIFY(searchField);

        // The caption reads on the accent: black on the fallback yellow.
        auto *button = item(window->contentItem(), "searchButton");
        QVERIFY(button);
        auto *caption = button->property("contentItem").value<QQuickItem *>();
        QVERIFY(caption);
        QVERIFY(!button->isEnabled());
        QCOMPARE(caption->property("color").value<QColor>(), theme.foreground());
        searchField->setProperty("text", "example");
        QVERIFY(button->isEnabled());
        QCOMPARE(caption->property("color").value<QColor>(), theme.accentForeground());
        searchField->setProperty("text", "");

        // Populating results updates the ListView model.
        auto *resultsList = item(window->contentItem(), "resultsList");
        QVERIFY(resultsList);
        QCOMPARE(resultsList->property("count").toInt(), 0);
        QVERIFY(backend.parseSearchJson(
            R"({"entries":[{"id":"dQw4w9WgXcQ","title":"Sample Clip","channel":"Demo","duration_string":"1:23","thumbnail":"qrc:/streamhub.svg"}]})",
            "demo"));
        QTRY_COMPARE(resultsList->property("count").toInt(), 1);

        // Keyboard-only spatial D-pad navigation: grid -> rail -> grid -> hero -> categories.
        QCOMPARE(window->property("focusZone").toString(), QString("grid"));
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(window->property("focusZone").toString(), QString("rail"));
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(window->property("focusZone").toString(), QString("grid"));
        QTest::keyClick(window, Qt::Key_Up);
        QCOMPARE(window->property("focusZone").toString(), QString("hero"));
        QTest::keyClick(window, Qt::Key_Up);
        QCOMPARE(window->property("focusZone").toString(), QString("categories"));

        backend.setTvMode(true);
        QTest::keyClick(window, Qt::Key_Up);
        auto *keyboard = window->findChild<QObject *>("tvSearch");
        QVERIFY(keyboard);
        QTRY_VERIFY(keyboard->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(keyboard->property("query").toString(), QString("q"));
        QTest::keyClick(window, Qt::Key_Right);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(keyboard->property("query").toString(), QString("qw"));
        QTest::keyClick(window, Qt::Key_Backspace);
        QCOMPARE(keyboard->property("query").toString(), QString("q"));
        QCOMPARE(keyboard->property("selection").toInt(), 11);
        QTest::keyClick(window, Qt::Key_Left);
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(keyboard->property("selection").toInt(), 19);
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(keyboard->property("selection").toInt(), 10);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(keyboard->property("selection").toInt(), 39);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!keyboard->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_Left);
        QTest::keyClick(window, Qt::Key_Up);
        QCOMPARE(window->property("railIndex").toInt(), -1);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(keyboard->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!keyboard->property("visible").toBool());
        for (int i = 0; i < backend.services().size() + 4; ++i)
            QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(window->property("railIndex").toInt(), int(backend.services().size()) + 2);
        QTest::keyClick(window, Qt::Key_Return);
        auto *guide = window->findChild<QObject *>("help");
        QVERIFY(guide);
        QTRY_VERIFY(guide->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!guide->property("visible").toBool());
        backend.setTvMode(false);

        // Control Center opens with C and closes cleanly with Escape.
        auto *cc = window->findChild<QObject *>("controlCenter");
        QVERIFY(cc);
        QTest::keyClick(window, 'C');
        QTRY_VERIFY(cc->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!cc->property("visible").toBool());

        QTest::keyClick(window, Qt::Key_F8);
        QTRY_VERIFY(window->property("showStats").toBool());
        QTest::keyClick(window, Qt::Key_F8);
        QTRY_VERIFY(!window->property("showStats").toBool());

        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void populatedTvGridFitsAndNavigates() {
        QTemporaryDir dir;
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        QJsonArray clips;
        for (int i = 0; i < 12; ++i)
            clips.append(QJsonObject{{"id", QString::number(10000000000LL + i)},
                                     {"title", "Studio sessions and new releases from December"},
                                     {"channel", "Demo"}, {"thumbnail", "qrc:/streamhub.svg"}});
        QFile history(dir.filePath("history.json"));
        QVERIFY(history.open(QIODevice::WriteOnly));
        QVERIFY(history.write(QJsonDocument(clips).toJson()) > 0);
        history.close();
        PlayerNetwork network;
        Backend backend(nullptr, history.fileName(), &network);
        backend.setTvMode(true);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        // Establish the windowed geometry before the offscreen platform
        // delivers its initial fullscreen configure event.
        window->showNormal();
        window->resize(960, 540);
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QVERIFY(backend.parseSearchJson(QJsonDocument(QJsonObject{{"entries", clips}}).toJson(), "demo"));
        auto *grid = item(window->contentItem(), "resultsList");
        QVERIFY(grid);
        QTRY_COMPARE(grid->property("count").toInt(), 12);
        QTRY_COMPARE(window->property("focusZone").toString(), QString("grid"));
        for (const int width : {960, 1280, 1920}) {
            window->resize(width, width * 9 / 16);
            QTRY_COMPARE(window->size(), QSize(width, width * 9 / 16));
            QTRY_COMPARE(grid->width(), qreal(width - 112)); // 72 px rail and two 20 px gutters
            const auto rows = grid->property("rowsVisible").toInt();
            QVERIFY(rows >= (width >= 1280 ? 2 : 1));
            const qreal unused = grid->height() - rows * grid->property("cellHeight").toReal();
            QVERIFY(unused >= 0 && unused < rows);
        }
        for (const auto &zone : {"history", "categories"}) {
            QTest::keyClick(window, Qt::Key_Up);
            QCOMPARE(window->property("focusZone").toString(), QString(zone));
        }
        for (const auto &zone : {"history", "grid"}) {
            QTest::keyClick(window, Qt::Key_Down);
            QCOMPARE(window->property("focusZone").toString(), QString(zone));
        }
    }

    void tvModelDetectionWorksBeforeBackendStartup() {
        QVERIFY(device::appleTvModel(QByteArray("Apple TV HD\0", 12)));
        QVERIFY(device::appleTvModel("AppleTV5,3"));
        QVERIFY(device::appleTvModel("J42dAP"));
        QVERIFY(!device::appleTvModel("Apple iPad mini 4"));
        QVERIFY(!device::appleTvModel("XPS 13"));
    }

    void idleInhibitionNeedsVisiblePlaybackProgress() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        Backend backend(nullptr, tmp.filePath("history.json"));
        QWindow window;
        PlaybackActivity activity(&window, &backend, 60);
        QSignalSpy holds(&activity, &PlaybackActivity::activeChanged);
        backend.notifyPlaybackState(true, false, 120);
        backend.playbackProgress(); // Hidden, no hold.
        window.show();
        backend.notifyPlaybackState(true, false, 121); // Metadata alone is insufficient.
        QVERIFY(holds.isEmpty());
        backend.playbackProgress();
        backend.playbackProgress();
        QCOMPARE(holds.size(), 1);
        QCOMPARE(holds.takeFirst().first().toBool(), true);
        backend.notifyPlaybackState(true, true, 121);
        backend.playbackProgress();
        QCOMPARE(holds.size(), 1);
        QCOMPARE(holds.takeFirst().first().toBool(), false);
        backend.notifyPlaybackState(true, false, 121);
        QVERIFY(holds.isEmpty());
        backend.playbackProgress();
        window.showMinimized();
        backend.playbackProgress();
        QCOMPARE(holds.size(), 2);
        QCOMPARE(holds.takeFirst().first().toBool(), true);
        QCOMPARE(holds.takeFirst().first().toBool(), false);
        window.showNormal();
        QVERIFY(holds.isEmpty());
        backend.playbackProgress();
        QTRY_COMPARE_WITH_TIMEOUT(holds.size(), 2, 1000); // Stalled player.
        QCOMPARE(holds.takeLast().first().toBool(), false);
        holds.clear();
        backend.playbackProgress();
        backend.notifyPlaybackState(false, false, 0);
        backend.playbackProgress();
        QCOMPARE(holds.size(), 2);
        QCOMPARE(holds.takeLast().first().toBool(), false);
    }

    void classifyFormFactorDetectsHostDevices() {
        QCOMPARE(Backend::classifyFormFactor("XPS 13 9315", 10, "", false), QString("laptop"));
        QCOMPARE(Backend::classifyFormFactor("Apple iPhone 6", 0, "", false), QString("phone"));
        QCOMPARE(Backend::classifyFormFactor("Apple iPad", 0, "", false), QString("tablet"));
        QCOMPARE(Backend::classifyFormFactor("Apple TV HD (j42d)", 0, "", false), QString("tv"));
        QCOMPARE(Backend::classifyFormFactor("XPS 13 9315", 10, "tv", false), QString("tv"));
        QCOMPARE(Backend::classifyFormFactor("XPS 13 9315", 10, "", true), QString("tv"));
        QCOMPARE(Backend::classifyFormFactor("Apple iPad mini 4", 0, "", false), QString("tablet"));
        QCOMPARE(Backend::classifyFormFactor("Apple iPhone 7", 0, "", false), QString("phone"));
        QCOMPARE(Backend::classifyFormFactor("XPS 13 9315", 10, "desktop", false), QString("desktop"));
    }
};

QTEST_MAIN(OmarchyStreamingTests)
#include "streamhub_tests.moc"
