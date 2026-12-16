// Drive the actual Qt window. Profiles, history, URLs and artwork are fixtures.
#include "backend.h"
#include "mediacontrol.h"
#include <QBuffer>
#include <atomic>
#include <cstdio>
#include <QDBusConnection>
#include <QDataStream>
#include <QDesktopServices>
#include "mpvitem.h"
#include "playbackmemory.h"
#include "theme.h"
#include "translator.h"
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlNetworkAccessManagerFactory>
#include <QPointer>
#include <QRegularExpression>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

class Pending final : public QNetworkReply {
public:
    Pending(const QNetworkRequest &r, QObject *parent) : QNetworkReply(parent) {
        setRequest(r);
        setUrl(r.url());
        open(ReadOnly);
    }
    void abort() override { setFinished(true); }
    QBuffer bytes;
    void fail() {
        setError(TimeoutError, "timeout");
        setFinished(true);
        emit finished();
    }
    void tlsFailure() {
        setError(SslHandshakeFailedError, "private fixture detail");
        setFinished(true);
        emit finished();
    }
    void refused(int status) {
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        setError(UnknownContentError, "private fixture detail");
        setFinished(true);
        emit finished();
    }
    void succeed(QByteArray data = "{\"contents\":[{\"videoRenderer\":{\"videoId\":\"abcdefghijk\",\"title\":{\"simpleText\":\"Recovered\"}}}]}") {
        bytes.setData(data);
        bytes.open(ReadOnly);
        setFinished(true);
        emit readyRead();
        emit finished();
    }
    qint64 bytesAvailable() const override { return bytes.bytesAvailable() + QNetworkReply::bytesAvailable(); }
    qint64 readData(char *dest, qint64 max) override { return bytes.atEnd() ? -1 : bytes.read(dest, max); }
};
class Offline final : public QNetworkAccessManager {
public:
    QPointer<Pending> last;
    int playerRequests = 0;
    int searchRequests = 0;
    QNetworkReply *createRequest(Operation, const QNetworkRequest &r, QIODevice *) override {
        if (r.url().path().endsWith("/player")) ++playerRequests;
        if (r.url().path().endsWith("/search")) ++searchRequests;
        return last = new Pending(r, this);
    }
};

// Qt Quick images have a separate network manager from the API. Never
// request a real thumbnail during fixture runs, even with network access.
class Artwork final : public QNetworkAccessManager {
public:
    using QNetworkAccessManager::QNetworkAccessManager;
    inline static std::atomic_int retryAttempts{0};
    QNetworkReply *createRequest(Operation action, const QNetworkRequest &req, QIODevice *data) override {
        if (req.url().host() == "retry-art.invalid" && ++retryAttempts == 1) {
            auto *reply = new Pending(req, this);
            QTimer::singleShot(0, reply, &Pending::fail);
            return reply;
        }
        const auto scheme = req.url().scheme();
        if (scheme == "http" || scheme == "https")
            return QNetworkAccessManager::createRequest(GetOperation, QNetworkRequest(QUrl("qrc:/streamhub.svg")));
        return QNetworkAccessManager::createRequest(action, req, data);
    }
};
class FixtureArtwork final : public QQmlNetworkAccessManagerFactory {
public:
    QNetworkAccessManager *create(QObject *parent) override { return new Artwork(parent); }
};

class WatchHandler final : public QObject {
    Q_OBJECT
public:
    WatchHandler() { QDesktopServices::setUrlHandler("https", this, "receive"); }
    ~WatchHandler() override { QDesktopServices::unsetUrlHandler("https"); }
    QList<QUrl> opened;
    Q_INVOKABLE void receive(const QUrl &url) { opened.append(url); }
};

class TvUi final : public QObject {
    Q_OBJECT
public:
    static void initMain() {
        if (!qEnvironmentVariableIsSet("TV_SYSTEM_ALLOCATOR")) device::configurePlaybackMemory();
    }
private:
    QTemporaryDir dir;
    QJsonArray clips;
    FixtureArtwork artwork;
    QQuickWindow *window = nullptr;
    const QString out = qEnvironmentVariable("TV_SHOTS");
    void shot(const QString &name) {
        if (out.isEmpty()) return;
        QTest::qWait(250);
        auto frame = window->grabWindow();
        QCOMPARE(frame.size(), window->size());
        QVERIFY(frame.save(QDir(out).filePath(name + ".png")));
    }
    static QQuickItem *visualChild(QQuickItem *parent, const QString &name) {
        // GridView delegates are parented to the scene, outside the QObject tree.
        if (parent->objectName() == name) return parent;
        for (auto *child : parent->childItems())
            if (auto *item = visualChild(child, name)) return item;
        return nullptr;
    }
    void press(Qt::Key key, int count = 1) {
        for (int i = 0; i < count; ++i) QTest::keyClick(window, key);
    }
    void repeatKey(Qt::Key key) {
        QKeyEvent repeat(QEvent::KeyPress, key, Qt::NoModifier,
                         key == Qt::Key_Return || key == Qt::Key_Enter ? QStringLiteral("\r") : QString(), true);
        QCoreApplication::sendEvent(window, &repeat);
    }
    QString zone() { return window->property("focusZone").toString(); }
    int selected() { return window->property("selectedIndex").toInt(); }
    void loadFixture(Offline &offline, Backend &backend, const QString &captions = {},
                     const QString &file = qEnvironmentVariable("TV_TEST_CLIP"), quint16 loopback = 0,
                     const QString &audio = {}, int expires = 12) {
        // Deliver a real parsed response without allowing mpv to contact an
        // external server. Substitute the test clip at the player boundary.
        QVERIFY(offline.last);
        if (offline.last->url().path() == "/sw.js_data")
            offline.last->succeed("[\"Cg0000000000000000000000000000\"]");
        QVERIFY(offline.last->url().path().endsWith("/player"));
        {
            QSignalBlocker block(&backend);
            offline.last->succeed("{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"expiresInSeconds\":"
                + QByteArray::number(expires)
                + ",\"formats\":[{\"height\":360,\"url\":\"https://test.invalid/a\"},{\"height\":720,\"url\":\"https://test.invalid/b\"}]}}");
        }
        emit backend.resolvingStreamChanged();
        const auto source = loopback ? QString("http://127.0.0.1:%1/video?token=private-check").arg(loopback)
                                     : QUrl::fromLocalFile(file).toString();
        emit backend.streamReady(source, audio, captions);
    }
    void load(QQmlApplicationEngine &engine, Backend &backend, Theme &theme, Translator &translator, bool tv = true) {
        engine.setNetworkAccessManagerFactory(&artwork);
        backend.setTvMode(tv);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        window->showNormal();
        if (tv) window->resize(1280, 720);
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QVERIFY(QTest::qWaitForWindowExposed(window));
        if (tv) QTRY_COMPARE(window->size(), QSize(1280, 720));
    }
    QByteArray results(int n) {
        QJsonArray list;
        for (int i = 0; i < n; ++i) list.append(clips[i]);
        return QJsonDocument(QJsonObject{{"entries", list}}).toJson();
    }
private slots:
    void initTestCase() {
        QVERIFY(dir.isValid());
        QQuickStyle::setStyle("Material");
        qmlRegisterType<MpvItem>("OmarchyStreaming", 1, 0, "MpvItem");
        const QStringList titles{"Coastlines from above", "A night at the observatory", "Behind the scenes at the Royal Opera House",
                                 "Life in the deep ocean", "London to Glasgow by rail", "Restoring a classic synthesizer"};
        for (int i = 0; i < 23; ++i) {
            const QString id = QString::number(10000000000LL + i);
            clips.append(QJsonObject{{"id", id}, {"url", "https://www.youtube.com/watch?v=" + id},
                {"title", titles[i % titles.size()]}, {"channel", i % 2 ? "Archive" : "Studio"},
                {"duration_string", "12:03"}, {"thumbnail", "qrc:/streamhub.svg"},
                {"position", (i+1)*.04*723}, {"duration", 723}, {"progress", (i+1)*.04}});
        }
    }
    void providerLayouts() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        const auto saved = profile.filePath("youtube-history.json");
        QFile file(saved);
        QVERIFY(file.open(QFile::WriteOnly));
        file.write(QJsonDocument(QJsonArray{clips[0], clips[1], clips[2], clips[3], clips[4], clips[5]}).toJson());
        file.close();
        Backend backend(nullptr, saved, &offline, true);
        QVERIFY(backend.parseSearchJson(results(23), "fixture"));
        QStringList warnings;
        QQmlApplicationEngine engine;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors) warnings << error.toString();
        });
        load(engine, backend, theme, translator);
        auto find = [this](const QString &name) { return visualChild(window->contentItem(), name); };
        QVERIFY(find("youtubeBrowse"));
        auto *list = find("resultsList");
        QVERIFY(list);
        QCOMPARE(list->property("columns").toInt(), 4);
        QCOMPARE(zone(), "grid");
        for (int i = 0; i < 20; ++i) {
            press(Qt::Key_Right);
            QCOMPARE(selected(), 1);
            press(Qt::Key_Left);
            QCOMPARE(selected(), 0);
        }
        press(Qt::Key_Right, 10);
        QCOMPARE(selected(), 3);
        press(Qt::Key_Down, 15);
        QCOMPARE(selected(), 22);
        press(Qt::Key_Up, 6);
        QTRY_COMPARE(zone(), "history");
        press(Qt::Key_Right, 20);
        QCOMPARE(window->property("historyIndex").toInt(), 5);
        press(Qt::Key_Left, 20);
        QCOMPARE(window->property("historyIndex").toInt(), 0);
        press(Qt::Key_Up);
        QCOMPARE(zone(), "categories");
        press(Qt::Key_Up);
        QCOMPARE(zone(), "search");
        press(Qt::Key_Right);
        QCOMPARE(zone(), "options");
        press(Qt::Key_Return);
        auto *menu = window->findChild<QObject *>("controlCenter");
        QVERIFY(menu);
        QTRY_VERIFY(menu->property("opened").toBool());
        press(Qt::Key_Escape);
        QTRY_VERIFY(!menu->property("visible").toBool());
        press(Qt::Key_Left);
        press(Qt::Key_Return);
        QTRY_VERIFY(backend.searchActive());
        auto *keyboard = window->findChild<QObject *>("tvSearch");
        QVERIFY(keyboard);
        QObject host;
        TvActivationAdaptor remote(&host, &backend, QDBusConnection("private-test"));
        const auto phone = QDBusMessage::createMethodCall(":1.2", "/", "test.remote", "Insert");
        const uint token = remote.searchSession();
        QVERIFY(token && remote.RemoteEditing(token, true, phone));
        const QString query = QString::fromUtf8("Café & 東京 + 42");
        QVERIFY(remote.SearchText(token, query, true, phone));
        QTRY_VERIFY(!backend.searchActive());
        QVERIFY(!remote.SearchText(token, "late", true, phone));
        QVERIFY(backend.searching());
        offline.last->fail();
        QTRY_VERIFY(!backend.searchError().isEmpty());
        QTRY_COMPARE(zone(), "hero");
        press(Qt::Key_Right);
        QCOMPARE(zone(), "web");
        press(Qt::Key_Left);
        press(Qt::Key_Return);
        QVERIFY(backend.searching());
        offline.last->succeed();
        QTRY_COMPARE(zone(), "grid");
        QCOMPARE(backend.results().size(), 1);
        QTRY_VERIFY(find("videoTile0"));
        press(Qt::Key_Escape);
        QCOMPARE(backend.activeCategory(), "Trending");
        QVERIFY(backend.searching());
        offline.last->succeed();
        QVERIFY(backend.parseSearchJson(results(23), "fixture"));
        backend.setTvMode(false);
        window->showNormal();
        for (const auto &size : {QSize(375,667), QSize(667,375), QSize(320,568), QSize(768,1024),
                                 QSize(1024,768), QSize(1366,768), QSize(1920,1080), QSize(375,667)}) {
            window->resize(size);
            QTRY_COMPARE(window->size(), size);
            QTest::qWait(50);
            auto *card = find("videoTile0");
            QVERIFY(card);
            QVERIFY(card->width() >= 258 && card->width() <= 530);
            QVERIFY(card->mapToScene({}).x() >= 0);
            QVERIFY(card->mapToScene({card->width(),0}).x() <= size.width() + 1);
            auto *image = find("thumbnail0");
            QVERIFY(image && image->height() > 0);
            QVERIFY(std::abs(image->width() / image->height() - 16./9) < .02);
            if (size.width() < 500) {
                QCOMPARE(list->property("columns").toInt(), 1);
                auto *first = find("resumeTile0");
                QVERIFY(first);
                QTRY_VERIFY(first->mapToScene({}).x() >= 0);
                QVERIFY(first->mapToScene({}).x() < 20);
            }
        }
        auto *field = find("searchField");
        QVERIFY(field && field->isVisible());
        press(Qt::Key_Slash);
        QTRY_VERIFY(field->hasActiveFocus());
        auto *hint = find("searchHint");
        QVERIFY(hint);
        QVERIFY(field->property("placeholderText").toString().isEmpty());
        field->setProperty("text", QString());
        QTRY_VERIFY(hint->isVisible());
        QVERIFY(hint->y() >= 3 && hint->y() + hint->height() <= field->height() - 3);
        QInputMethodEvent edit;
        edit.setCommitString(query);
        QCoreApplication::sendEvent(window, &edit);
        QCOMPARE(field->property("text").toString(), query);
        QVERIFY(!hint->isVisible());
        press(Qt::Key_Backspace);
        QCOMPARE(field->property("text").toString(), query.chopped(1));
        press(Qt::Key_Return);
        QTRY_VERIFY(backend.searching());
        QVERIFY(!field->hasActiveFocus());
        offline.last->succeed();
        QTRY_COMPARE(zone(), "grid");
        const auto beforeBack = offline.searchRequests;
        press(Qt::Key_Escape);
        QTRY_COMPARE(backend.activeCategory(), "Trending");
        QVERIFY(!backend.searching());
        QCOMPARE(offline.searchRequests, beforeBack);
        QTRY_COMPARE(zone(), "grid");
        auto *options = find("youtubeOptions");
        QVERIFY(options);
        const auto pos = options->mapToScene({20,20}).toPoint();
        auto *finger = QTest::createTouchDevice();
        QTest::touchEvent(window, finger).press(0, pos, window);
        QTest::touchEvent(window, finger).release(0, pos, window);
        QTRY_VERIFY(menu->property("opened").toBool());
        press(Qt::Key_Escape);
        QTRY_VERIFY(!menu->property("visible").toBool());
        window->resize(1280,720);
        QTRY_COMPARE(window->size(), QSize(1280,720));
        backend.setYoutubeMode(false);
        QTRY_VERIFY(!find("youtubeBrowse"));
        backend.setYoutubeMode(true);
        QTRY_VERIFY(find("youtubeBrowse"));
        QTRY_COMPARE(zone(), "grid");
        QVERIFY(!window->findChild<MpvItem *>());
        if (!warnings.isEmpty()) qWarning().noquote() << warnings.join('\n');
        QVERIFY(warnings.isEmpty());
    }

    void thumbnailRecovery() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        auto item = clips[0].toObject();
        item["thumbnail"] = "https://retry-art.invalid/one.jpg";
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        QFile file(profile.filePath("thumbnail-retry.json"));
        QVERIFY(file.open(QFile::WriteOnly));
        file.write(QJsonDocument(QJsonArray{item}).toJson());
        file.close();
        Artwork::retryAttempts = 0;
        Backend backend(nullptr, file.fileName(), &offline, true);
        QVERIFY(backend.parseSearchJson(results(2), "fixture"));
        QQmlApplicationEngine engine;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("QML Thumbnail: timeout$")));
        load(engine, backend, theme, translator);
        const auto status = [this] {
            auto *img = visualChild(window->contentItem(), "historyThumbnail0");
            return img ? img->property("status").toInt() : -1;
        };
        QTRY_COMPARE(status(), 3);  // Image.Error
        QCOMPARE(Artwork::retryAttempts.load(), 1);
        backend.loadCategory("Music");
        offline.last->fail();
        QTRY_COMPARE(status(), 3);
        QCOMPARE(Artwork::retryAttempts.load(), 1);
        backend.retrySearch();
        offline.last->succeed();
        QTRY_COMPARE(status(), 1);  // Image.Ready, same URL
        QCOMPARE(Artwork::retryAttempts.load(), 2);
        backend.loadCategory("Music");
        offline.last->succeed();
        QTest::qWait(120);
        QCOMPARE(status(), 1);
        QCOMPARE(Artwork::retryAttempts.load(), 2);
    }
    void providerSearchSwitch() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, dir.filePath("switch.json"), &offline, true);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        const auto find = [this](const QString &name) {
            return visualChild(window->contentItem(), name);
        };
        backend.loadCategory("Music");
        offline.last->succeed(R"({"contents":[{"videoRenderer":{"videoId":"musictest01","title":{"simpleText":"Music selection"}}}]})");
        const auto musicRows = backend.results();
        QCOMPARE(musicRows.size(), 1);
        QCOMPARE(window->property("catIndex").toInt(), 2);
        press(Qt::Key_Slash);
        QTRY_VERIFY(backend.searchActive());
        QObject host;
        TvActivationAdaptor remote(&host, &backend, QDBusConnection("private-test"));
        const auto phone = QDBusMessage::createMethodCall(":1.2", "/", "test.remote", "Insert");
        const uint token = remote.searchSession();
        const auto text = QString::fromUtf8("Café 夢 & Jazz");
        QVERIFY(token && remote.RemoteEditing(token, true, phone));
        QVERIFY(remote.SearchText(token, text, true, phone));
        QTRY_VERIFY(backend.searching());
        offline.last->succeed();
        QTRY_COMPARE(zone(), "grid");
        for (const bool native : {false, true}) {
            remote.ActivateApp(native, false);
            QTRY_COMPARE(bool(find("youtubeBrowse")), native);
            QVERIFY(find("searchField"));
            QCOMPARE(find("searchField")->property("text").toString(), text);
            QVERIFY(!backend.searching());
            QCOMPARE(backend.results().size(), 1);
            QCOMPARE(window->property("catIndex").toInt(), 2);
            QVERIFY(!remote.SearchText(token, "late", true, phone));
        }
        const int requests = offline.searchRequests;
        QVERIFY(backend.results() != musicRows);
        press(Qt::Key_Escape);
        QTRY_COMPARE(backend.activeCategory(), "Music");
        QCOMPARE(find("searchField")->property("text").toString(), QString());
        QVERIFY(!backend.searching());
        QCOMPARE(backend.results(), musicRows);
        QCOMPARE(offline.searchRequests, requests);
        QTRY_COMPARE(zone(), "grid");
        backend.setTvMode(false);
        window->resize(1440, 900);
        const auto tiledSize = window->size();
        for (const bool native : {false, true}) {
            remote.ActivateApp(native, false);
            QTRY_COMPARE(bool(find("youtubeBrowse")), native);
            QCOMPARE(window->size(), tiledSize);
        }
        press(Qt::Key_Slash);
        QTRY_VERIFY(find("searchField")->hasActiveFocus());
        press(Qt::Key_Escape);
        QTRY_VERIFY(!find("searchField")->hasActiveFocus());
        press(Qt::Key_C);
        QTRY_VERIFY(window->property("typing").toBool());
        press(Qt::Key_Escape);
        QTRY_VERIFY(!window->property("typing").toBool());
        remote.ActivateTV(true, false);
        QVERIFY(backend.tvMode());
        press(Qt::Key_Slash);
        QTRY_VERIFY(remote.searchSession() != 0);
        press(Qt::Key_Escape);
        QTRY_VERIFY(!remote.searchSession());
    }

    void mirroredShelf_data() {
        QTest::addColumn<bool>("rtl");
        QTest::newRow("left-to-right") << false;
        QTest::newRow("right-to-left") << true;
    }
    void mirroredShelf() {
        QFETCH(bool, rtl);
        Translator translator(dir.filePath("language"));
        const auto previous = QGuiApplication::layoutDirection();
        const auto originalForm = qgetenv("STREAMHUB_FORM_FACTOR");
        const auto restore = qScopeGuard([previous, originalForm] {
            QGuiApplication::setLayoutDirection(previous);
            if (originalForm.isNull()) qunsetenv("STREAMHUB_FORM_FACTOR");
            else qputenv("STREAMHUB_FORM_FACTOR", originalForm);
        });
        qputenv("STREAMHUB_FORM_FACTOR", "phone");
        QGuiApplication::setLayoutDirection(rtl ? Qt::RightToLeft : Qt::LeftToRight);
        Theme theme(dir.path());
        Offline offline;
        QFile file(dir.filePath("mirrored.json"));
        QVERIFY(file.open(QFile::WriteOnly));
        file.write(QJsonDocument(QJsonArray{clips[0], clips[1], clips[2], clips[3], clips[4], clips[5]}).toJson());
        file.close();
        Backend backend(nullptr, file.fileName(), &offline, true);
        QVERIFY(backend.parseSearchJson(results(23), "fixture"));
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator, false);
        QCOMPARE(window->property("rightToLeft").toBool(), rtl);
        QCOMPARE(backend.formFactor(), QString("phone"));
        QTest::qWait(80);
        const auto visible = [this, rtl](int index, int pad) {
            auto *tile = visualChild(window->contentItem(), "resumeTile" + QString::number(index));
            if (!tile || !tile->isVisible()) return false;
            const auto edge = rtl ? window->width() - tile->mapToScene({tile->width(),0}).x()
                                  : tile->mapToScene({}).x();
            return std::abs(edge - pad) < 2;
        };
        for (auto size : {QSize(375,667), QSize(667,375), QSize(768,1024), QSize(320,568), QSize(375,667)}) {
            window->resize(size);
            QTRY_COMPARE(window->size(), size);
            QTest::qWait(70);
            const auto detail = [this, size] {
                QString message;
                QDebug log(&message);
                log << size << window->size();
                for (const auto *name : {"resultsList", "historyList", "resumeTile0"}) {
                    auto *item = visualChild(window->contentItem(), name);
                    if (!item) { log << name << "missing"; continue; }
                    log << name << item->size() << item->mapToScene({}) << item->isVisible();
                    for (const auto *attr : {"originX", "contentX", "contentY", "currentIndex", "count"})
                        if (item->property(attr).isValid()) log << attr << item->property(attr).toDouble();
                }
                return message;
            };
            QTRY_VERIFY2_WITH_TIMEOUT(visible(0, size.width() < 560 ? 14 : 20), qPrintable(detail()), 800);
        }
        press(Qt::Key_Up);
        QCOMPARE(zone(), "history");
        press(rtl ? Qt::Key_Left : Qt::Key_Right, 10);
        QCOMPARE(window->property("historyIndex").toInt(), 5);
        const auto lastInView = [this] {
            auto *tile = visualChild(window->contentItem(), "resumeTile5");
            return tile && tile->isVisible() && tile->mapToScene({}).x() >= 13 &&
                   tile->mapToScene({tile->width(), 0}).x() <= window->width() - 13;
        };
        QTRY_VERIFY(lastInView());
        press(Qt::Key_Up);
        QCOMPARE(zone(), "categories");
        auto *row = visualChild(window->contentItem(), "historyList");
        QVERIFY(row && QMetaObject::invokeMethod(row, "positionViewAtBeginning"));
        QTRY_VERIFY(visible(0, 14));
        press(Qt::Key_Down);
        QCOMPARE(zone(), "history");
        QTRY_VERIFY(lastInView());
        press(rtl ? Qt::Key_Right : Qt::Key_Left, 10);
        QCOMPARE(window->property("historyIndex").toInt(), 0);
        QTRY_VERIFY(visible(0, 14));
    }
    void touchPlayback() {
        const auto clip = qEnvironmentVariable("TV_TEST_CLIP");
        if (clip.isEmpty()) QSKIP("Requires the EGL playback fixture");
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, dir.filePath("touch.json"), &offline, true);
        QStringList warnings;
        QQmlApplicationEngine engine;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors) warnings << error.toString();
        });
        load(engine, backend, theme, translator);
        backend.setTvMode(false);
        window->showNormal();
        // Drain the platform's initial full-screen geometry before resizing.
        QTest::qWait(80);
        window->resize(375,667);
        QTest::qWait(50);
        QTRY_COMPARE(window->size(), QSize(375,667));
        auto find = [this](const QString &name) { return visualChild(window->contentItem(), name); };
        const auto click = [&](const QString &name, double fraction = .5) {
            auto *item = find(name);
            QVERIFY(item && item->isVisible() && item->isEnabled());
            QVERIFY(item->height() >= 44);
            QPoint p = item->mapToScene({item->width()*fraction, item->height()/2}).toPoint();
            QVERIFY(QRect(QPoint(), window->size()).contains(p));
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, p);
        };
        backend.playVideo(QUrl::fromLocalFile(clip).toString(), "A long title for the native touch player on a phone and tablet");
        auto *p = window->findChild<MpvItem *>();
        QVERIFY(p);
        QTRY_VERIFY(p->loaded() && p->position() > .1 && p->seekable());
        QCOMPARE(window->size(), QSize(375,667));
        QVERIFY(window->property("touchMode").toBool());
        QTRY_VERIFY(find("touchPlayback"));
        QVERIFY(!find("desktopPlayback"));
        click("touchPause");
        QTRY_VERIFY(p->paused());
        QVERIFY(!find("touchCaptions")->isEnabled());
        QVERIFY(!find("touchQuality")->isEnabled());
        shot("touch-phone");
        click("touchForward");
        QTRY_VERIFY(p->position() >= 9);
        click("touchRewind");
        QTRY_VERIFY(p->position() <= 2);
        click("touchScrub", .5);
        QTRY_VERIFY(std::abs(p->position() - p->duration() / 2) < 1);
        // Long GOPs made the two relative button presses land on different
        // keyframes. The pause position should survive a round trip.
        const double origin = p->position();
        for (int i = 0; i < 3; ++i) {
            press(Qt::Key_Right);
            QTRY_VERIFY_WITH_TIMEOUT(std::abs(p->position() - origin - 5) < .45, 2400);
            press(Qt::Key_Left);
            QTRY_VERIFY_WITH_TIMEOUT(std::abs(p->position() - origin) < .45, 2400);
        }
        click("touchRate");
        QTRY_VERIFY(p->speed() != 1);
        click("touchMute");
        QTRY_COMPARE(p->volume(), 0);
        click("touchMute");
        QTRY_VERIFY(p->volume() > 0);
        window->resize(667,375);
        QTRY_COMPARE(window->size(), QSize(667,375));
        QCOMPARE(window->findChild<MpvItem *>(), p);
        QVERIFY(p->loaded() && p->paused());
        shot("touch-landscape");
        window->resize(1024,650);
        QTRY_VERIFY(find("desktopPlayback"));
        QCOMPARE(window->findChild<MpvItem *>(), p);
        QVERIFY(p->loaded() && p->paused());
        window->resize(320,568);
        QTRY_VERIFY(find("touchPlayback"));
        click("touchPause");
        QTRY_VERIFY(!p->paused());
        click("touchBack");
        QTRY_VERIFY(!backend.playing());
        QTRY_VERIFY(!window->findChild<MpvItem *>());
        if (!warnings.isEmpty()) qWarning().noquote() << warnings.join('\n');
        QVERIFY(warnings.isEmpty());
    }

    void appManagerLayouts() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Backend backend(nullptr, profile.filePath("history.json"), &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator, false);
        window->setMinimumSize(QSize(280, 240));
        auto *menu = window->findChild<QObject *>("servicesModal");
        QVERIFY(menu);
        QVERIFY(backend.parseSearchJson(results(5), "fixture"));
        for (const auto &size : {QSize(1280, 720), QSize(768, 1024), QSize(375, 667), QSize(320, 568), QSize(667, 375)}) {
            // The window geometry changes synchronously. Qt Quick lays out
            // the new rail and its pointer targets on the next frame.
            QSignalSpy frames(window, &QQuickWindow::frameSwapped);
            window->resize(size);
            window->update();
            QTRY_COMPARE(window->size(), size);
            QTRY_VERIFY(!frames.isEmpty());
            const auto dimensions = QString::number(size.width()) + "x" + QString::number(size.height());
            shot("hub-" + dimensions);
            auto find = [&](const QString &name) { return visualChild(window->contentItem(), name); };
            const bool compact = window->property("compact").toBool();
            auto *entry = find(compact ? "compactApps" : "manageApps");
            QVERIFY(entry && entry->isVisible());
            if (compact) {
                QCOMPARE(find("compactNav")->height(), 56);
                QVERIFY(!find("hubRail")->isVisible());
                auto *controls = find("caption-compactAction3");
                QVERIFY(controls && !controls->property("truncated").toBool());
            } else QCOMPARE(find("hubRail")->width(), 72);
            const auto point = entry->mapToScene(QPointF(entry->width()/2, entry->height()/2)).toPoint();
            QVERIFY(QRect(QPoint(), size).contains(point));
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point);
            QTRY_VERIFY(menu->property("opened").toBool());
            QTRY_VERIFY(find("label-toggle-netflix"));
            const auto *toggle = find("toggle-netflix");
            QVERIFY(toggle && toggle->height() >= 44);
            QVERIFY(!find("label-toggle-netflix")->property("truncated").toBool());
            QVERIFY(!find("label-youtubeLogin")->property("truncated").toBool());
            if (size.height() >= 560 && size.width() >= 320) {
                const auto *title = find("title-iplayer");
                QVERIFY(title && !title->property("truncated").toBool());
            }
            shot("apps-" + dimensions);
            press(Qt::Key_Escape);
            QTRY_VERIFY(!menu->property("visible").toBool());
        }
    }

    void sidebarNavigation() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Backend backend(nullptr, profile.filePath("history.json"), &offline);
        auto preferences = [&](const QJsonObject &data) {
            QFile settings(profile.filePath("services.json"));
            QVERIFY(settings.open(QIODevice::WriteOnly | QIODevice::Truncate));
            const auto bytes = QJsonDocument(data).toJson();
            QCOMPARE(settings.write(bytes), bytes.size());
        };
        QJsonObject enabled;
        for (const auto &app : backend.allServices()) enabled.insert(app.toMap()["id"].toString(), true);
        QJsonArray extra;
        for (int i = 0; i < 32; ++i)
            extra.append(QJsonObject{{"id", QString("custom-site-%1").arg(i)}, {"name", QString("Site %1").arg(i)},
                                     {"url", "https://media.invalid"}, {"badge", "TV"}, {"enabled", true}});
        preferences({{"enabled", enabled}, {"custom", extra}});
        backend.refreshProviderApps();
        QCOMPARE(backend.services().size(), enabled.size() + extra.size());
        QQmlApplicationEngine engine;
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        load(engine, backend, theme, translator, false);
        window->resize(640, 420);
        QTRY_COMPARE(window->size(), QSize(640, 420));
        QVERIFY(backend.parseSearchJson(results(1), "fixture"));
        auto find = [&](const QString &name) { return visualChild(window->contentItem(), name); };
        auto onManager = [&] {
            const auto *button = find("manageApps");
            return button && button->isVisible() && button->property("chosen").toBool();
        };
        auto focused = [&](const QString &name) {
            const auto *item = find(name);
            return item && item->isVisible() && item->property("focused").toBool();
        };
        auto revealed = [&](const QString &id) {
            auto *view = find("railServices");
            auto *row = find("rail-" + id);
            if (!view || !row || !focused(row->objectName())) return false;
            const auto y = row->mapToItem(view, QPointF()).y();
            return y >= -0.5 && y + row->height() <= view->height() + 0.5;
        };
        press(Qt::Key_Left);
        QTRY_VERIFY(revealed("youtube"));
        QVERIFY(!find("rail-custom-site-31"));
        press(Qt::Key_Down, 5);
        QTRY_VERIFY(revealed("iplayer"));
        shot("rail-iplayer");
        press(Qt::Key_Down, 6);
        QTRY_VERIFY(revealed("jellyfin"));
        press(Qt::Key_Down, 32);
        QTRY_VERIFY(revealed("custom-site-31"));
        QVERIFY(!find("rail-youtube"));
        QVERIFY(backend.setProviderApp("netflix", false));
        QTRY_VERIFY(revealed("custom-site-31"));
        press(Qt::Key_Up, 31);
        QTRY_VERIFY(revealed("custom-site-0"));
        press(Qt::Key_Down, 33);
        QTRY_VERIFY(onManager());

        // A CLI edit is picked up when the manager opens. The focused + action
        // must follow the new end of the service list rather than its old index.
        preferences({{"enabled", QJsonObject{{"netflix", false}, {"prime", false}}}});
        press(Qt::Key_Return);
        auto *menu = window->findChild<QObject *>("servicesModal");
        QVERIFY(menu);
        QTRY_VERIFY(menu->property("opened").toBool());
        QTRY_COMPARE(backend.services().size(), 4);
        press(Qt::Key_Escape);
        QTRY_VERIFY(!menu->property("visible").toBool());
        QTRY_VERIFY(onManager());
        QCOMPARE(window->property("railIndex").toInt(), backend.services().size() + 1);
        press(Qt::Key_Right);
        QTRY_COMPARE(zone(), "grid");

        window->resize(375, 667);
        QTRY_VERIFY(window->property("compact").toBool());
        press(Qt::Key_Left);
        QTRY_VERIFY(focused("compactAction0"));
        press(Qt::Key_Right, 2);
        QTRY_VERIFY(focused("compactApps"));
        shot("compact-apps-focus");
        press(Qt::Key_Return);
        QTRY_VERIFY(menu->property("opened").toBool());
        press(Qt::Key_Escape);
        QTRY_VERIFY(focused("compactApps"));
        press(Qt::Key_Up);
        QTRY_COMPARE(zone(), "grid");
        press(Qt::Key_Down);
        QTRY_VERIFY(focused("compactApps"));
        press(Qt::Key_Left);
        QTRY_VERIFY(focused("compactAction1"));
        press(Qt::Key_Return);
        QTRY_VERIFY(window->property("typing").toBool());
        press(Qt::Key_Escape);
        QTRY_VERIFY(focused("compactAction1"));
        window->resize(768, 1024);
        QTRY_VERIFY(!window->property("compact").toBool());
        QTRY_VERIFY(onManager());
        press(Qt::Key_Up, 2);
        QTRY_VERIFY(revealed("iplayer"));

        backend.setTvMode(true);
        window->showNormal();
        window->resize(1280, 720);
        QTRY_COMPARE(window->size(), QSize(1280, 720));
        preferences({{"enabled", enabled}, {"custom", extra}});
        backend.refreshProviderApps();
        QTRY_VERIFY(revealed("iplayer"));
        press(Qt::Key_Down, 38);
        QTRY_VERIFY(revealed("custom-site-31"));
        shot("rail-tv-last");
        press(Qt::Key_Down, 2);
        QTRY_VERIFY(onManager());
        preferences({});
        backend.refreshProviderApps();
        QTRY_VERIFY(onManager());
        QCOMPARE(window->property("railIndex").toInt(), backend.services().size() + 1);
        press(Qt::Key_Up, 2);
        QTRY_VERIFY(revealed("iplayer"));
        QVERIFY(warnings.isEmpty());
    }

    void appManagerDirectional() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Backend backend(nullptr, profile.filePath("history.json"), &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator, false);
        window->setMinimumSize(QSize(280, 240));
        auto *menu = window->findChild<QObject *>("servicesModal");
        QVERIFY(menu);
        auto focused = [&](const QString &name) {
            auto *item = visualChild(window->contentItem(), name);
            return item && item->hasActiveFocus() && item->isVisible();
        };
        for (auto size : {QSize(375, 667), QSize(568, 320), QSize(1280, 720)}) {
            window->resize(size);
            QTRY_COMPARE(window->size(), size);
            QTest::keyClick(window, Qt::Key_Comma, Qt::ControlModifier);
            QTRY_VERIFY(menu->property("opened").toBool());
            press(Qt::Key_Home);
            press(Qt::Key_Up);
            QTRY_VERIFY(focused("closeManager"));
            press(Qt::Key_Down);
            QTRY_VERIFY(focused("providerList"));
            press(Qt::Key_End);
            press(Qt::Key_Down);
            QTRY_VERIFY(focused("youtubeLogin"));
            press(Qt::Key_Return);
            QTRY_VERIFY(focused("loginSignIn"));
            press(Qt::Key_Down);
            QTRY_VERIFY(focused("loginChoice0"));
            if (size.height() < 370) {
                press(Qt::Key_Right);
                QTRY_VERIFY(focused("loginChoice1"));
                press(Qt::Key_Down);
            } else press(Qt::Key_Down, 3);
            QTRY_VERIFY(focused("loginChoice3"));
            shot("login-focus-" + QString::number(size.width()));
            press(Qt::Key_Escape);
            QTRY_VERIFY(focused("youtubeLogin"));
            press(Qt::Key_Left);
            QTRY_VERIFY(focused("newApp"));
            press(Qt::Key_Return);
            QTRY_VERIFY(focused("customNameField"));
            press(Qt::Key_Down);
            QTRY_VERIFY(focused("customUrlField"));
            press(Qt::Key_Up);
            QTRY_VERIFY(focused("customNameField"));
            press(Qt::Key_Escape);
            QTRY_VERIFY(focused("newApp"));
            press(Qt::Key_Up);
            QTRY_VERIFY(focused("providerList"));
            press(Qt::Key_Escape);
            QTRY_VERIFY(!menu->property("visible").toBool());
        }
        QCOMPARE(offline.playerRequests, 0);
    }

    void appManagerRoundTrip() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        const auto history = profile.filePath("history.json");
        Backend backend(nullptr, history, &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator, false);
        window->resize(375, 667);
        QTRY_COMPARE(window->size(), QSize(375, 667));
        auto find = [this](const QString &name) { return visualChild(window->contentItem(), name); };
        auto *menu = window->findChild<QObject *>("servicesModal");
        QVERIFY(menu);
        auto *finger = QTest::createTouchDevice();
        const auto touch = [&](const QString &name) {
            QTRY_VERIFY(find(name) && find(name)->isVisible() && find(name)->isEnabled() &&
                        find(name)->height() >= 44 && find(name)->width() >= 44);
            auto *item = find(name);
            QPoint p = item->mapToScene({item->width()/2, item->height()/2}).toPoint();
            QVERIFY(QRect(QPoint(), window->size()).contains(p));
            QTest::touchEvent(window, finger).press(0, p, window);
            QTest::touchEvent(window, finger).release(0, p, window);
        };
        touch("compactApps");
        QTRY_VERIFY(menu->property("opened").toBool());
        touch("toggle-netflix");
        QTRY_VERIFY(backend.providerApps().contains("netflix"));
        auto *list = find("providerList");
        QVERIFY(list);
        QTRY_COMPARE(list->property("currentIndex").toInt(), 1);
        press(Qt::Key_Return);
        QTRY_VERIFY(!backend.providerApps().contains("netflix"));
        QCOMPARE(list->property("currentIndex").toInt(), 1);
        press(Qt::Key_Down, 2);
        press(Qt::Key_Return);
        QTRY_VERIFY(backend.providerApps().contains("disney"));
        QCOMPARE(list->property("currentIndex").toInt(), 3);
        touch("youtubeLogin");
        QTRY_COMPARE(menu->property("page").toString(), "login");
        shot("app-login");
        press(Qt::Key_Escape);
        QTRY_VERIFY(menu->property("opened").toBool());
        QTRY_COMPARE(menu->property("page").toString(), "apps");
        touch("newApp");
        QTRY_COMPARE(menu->property("page").toString(), "add");
        auto *name = find("customNameField");
        auto *address = find("customUrlField");
        QVERIFY(name && address);
        QVERIFY(name->setProperty("text", QString::fromUtf8("Café & 東京")));
        press(Qt::Key_Return);
        QTRY_VERIFY(address->hasActiveFocus());
        QVERIFY(address->setProperty("text", "invalid address"));
        press(Qt::Key_Return);
        QTRY_VERIFY(!menu->property("notice").toString().isEmpty());
        shot("app-invalid");
        QVERIFY(address->setProperty("text", "https://media.invalid/" + QString(8300, 'a')));
        press(Qt::Key_Return);
        QCOMPARE(menu->property("page").toString(), "add");
        QCOMPARE(backend.allServices().size(), 12);
        QVERIFY(address->setProperty("text", "https://media.invalid/library"));
        press(Qt::Key_Up);
        QTRY_VERIFY(name->hasActiveFocus());
        press(Qt::Key_Return);
        QTRY_VERIFY(address->hasActiveFocus());
        repeatKey(Qt::Key_Return);
        repeatKey(Qt::Key_Enter);
        QCOMPARE(menu->property("page").toString(), "add");
        QCOMPARE(backend.allServices().size(), 12);
        touch("addApp");
        QTRY_COMPARE(menu->property("page").toString(), "apps");
        QTRY_VERIFY(backend.providerApps().contains("custom-caf"));
        QCOMPARE(list->property("currentIndex").toInt(), 12);
        shot("app-custom");
        press(Qt::Key_Escape);
        QTRY_VERIFY(!menu->property("visible").toBool());
        Backend other(nullptr, history, &offline);
        QVERIFY(other.setProviderApp("twitch", true));
        QTest::keyClick(window, Qt::Key_Comma, Qt::ControlModifier);
        QTRY_VERIFY(menu->property("opened").toBool());
        QTRY_VERIFY(backend.providerApps().contains("twitch"));
        QTRY_COMPARE(list->property("currentIndex").toInt(), 12);
        press(Qt::Key_End);
        press(Qt::Key_Return);
        QTRY_VERIFY(!backend.providerApps().contains("custom-caf"));
        QCOMPARE(backend.allServices().size(), 13);
        press(Qt::Key_Left);
        QCOMPARE(menu->property("column").toInt(), 1);
        press(Qt::Key_Right);
        press(Qt::Key_Return);
        QTRY_COMPARE(menu->property("page").toString(), "detail");
        press(Qt::Key_Escape);
        QTRY_COMPARE(menu->property("page").toString(), "apps");
        QCOMPARE(menu->property("column").toInt(), 2);
        press(Qt::Key_Left);
        press(Qt::Key_Return);
        QTRY_VERIFY(backend.providerApps().contains("custom-caf"));
        touch("options-custom-caf");
        QTRY_COMPARE(menu->property("page").toString(), "detail");
        press(Qt::Key_Return);
        QTRY_VERIFY(menu->property("confirm").toBool());
        // Holding the first press must never confirm deletion.
        repeatKey(Qt::Key_Return);
        repeatKey(Qt::Key_Enter);
        QTRY_VERIFY(menu->property("confirm").toBool());
        QCOMPARE(backend.allServices().size(), 13);
        press(Qt::Key_Up);
        press(Qt::Key_Down);
        QVERIFY(!menu->property("confirm").toBool());
        press(Qt::Key_Return);
        QTRY_VERIFY(menu->property("confirm").toBool());
        press(Qt::Key_Return);
        QTRY_COMPARE(backend.allServices().size(), 12);
        QVERIFY(!backend.providerApps().contains("custom-caf"));
        QCOMPARE(offline.playerRequests, 0);
    }

    void browse() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, dir.filePath("browse.json"), &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QVERIFY(window);
        shot("empty");
        QVERIFY(backend.parseSearchJson(results(1), "demo"));
        QTRY_COMPARE(zone(), "grid");
        shot("single");
        press(Qt::Key_Right, 4);
        press(Qt::Key_Down, 4);
        QCOMPARE(selected(), 0);
        QVERIFY(backend.parseSearchJson(results(5), "demo"));
        shot("partial");
        QVERIFY(backend.parseSearchJson(results(23), "demo"));
        press(Qt::Key_Down, 20);
        const int bottom = selected();
        QVERIFY(bottom >= 18);
        press(Qt::Key_Down);
        QCOMPARE(selected(), bottom);
        press(Qt::Key_Right, 6);
        QCOMPARE(selected(), 22);
        shot("last");
        press(Qt::Key_Escape);
        QCOMPARE(zone(), "rail");
        press(Qt::Key_Right);
        QCOMPARE(selected(), 22);
        press(Qt::Key_Slash);
        auto *search = window->findChild<QObject *>("tvSearch");
        QVERIFY(search);
        QTRY_VERIFY(search->property("opened").toBool());
        shot("keyboard");
        press(Qt::Key_Escape);
        QTRY_VERIFY(!search->property("visible").toBool());
        QCOMPARE(selected(), 22);
        press(Qt::Key_Escape);
        press(Qt::Key_Down, backend.services().size()+1);
        press(Qt::Key_Return);
        auto *services = window->findChild<QObject *>("servicesModal");
        QVERIFY(services);
        QTRY_VERIFY(services->property("opened").toBool());
        shot("services");
        const int n = backend.services().size();
        press(Qt::Key_Down);
        press(Qt::Key_Right);
        press(Qt::Key_Return);
        QTRY_VERIFY(backend.providerApps().contains("netflix"));
        QCOMPARE(backend.services().size(), n);
        shot("app-enabled");
        press(Qt::Key_Return);
        QTRY_VERIFY(!backend.providerApps().contains("netflix"));
        QTRY_COMPARE(backend.services().size(), n - 1);
        press(Qt::Key_Return);
        QTRY_COMPARE(backend.services().size(), n);
        QVERIFY(backend.providerApps().contains("netflix"));
        press(Qt::Key_Down, 20);
        QCOMPARE(services->property("row").toInt(), backend.allServices().size()+1);
        shot("services-bottom");
        press(Qt::Key_Return);
        auto *name = window->findChild<QObject *>("serviceName");
        QVERIFY(name);
        QTRY_VERIFY(name->property("opened").toBool());
        QVERIFY(!backend.searchActive());
        press(Qt::Key_Escape);
        QTRY_VERIFY(!name->property("visible").toBool());
        repeatKey(Qt::Key_Escape);
        repeatKey(Qt::Key_Back);
        QVERIFY(services->property("visible").toBool());
        press(Qt::Key_Escape);
        QTRY_VERIFY(!services->property("visible").toBool());
        press(Qt::Key_Down);
        press(Qt::Key_Return);
        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTRY_VERIFY(help->property("opened").toBool());
        shot("help");
        press(Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());
        // Keep host sink names and the real PipeWire server out of fixtures.
        QFile client(dir.filePath("pactl"));
        QVERIFY(client.open(QIODevice::WriteOnly));
        client.write("#!/bin/sh\nif [ \"$1\" = get-default-sink ]; then echo auto_null; "
                     "else echo '[{\"name\":\"auto_null\"}]'; fi\n");
        client.close();
        QVERIFY(client.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto path = qgetenv("PATH");
        qputenv("PATH", dir.path().toUtf8());
        press(Qt::Key_C);
        qputenv("PATH", path);
        auto *control = window->findChild<QObject *>("controlCenter");
        QVERIFY(control);
        QTRY_VERIFY(control->property("opened").toBool());
        QTRY_VERIFY(!backend.audioBusy());
        QVERIFY(backend.audioSinks().isEmpty());
        QVERIFY(backend.audioError().isEmpty());
        shot("controls");
        press(Qt::Key_Right, 8);
        QCOMPARE(control->property("column").toInt(), 2);
        press(Qt::Key_Down);
        QCOMPARE(control->property("row").toInt(), 1);
        QCOMPARE(control->property("column").toInt(), 0);
        press(Qt::Key_Escape);
        QTRY_VERIFY(!control->property("visible").toBool());
    }
    void customServiceRoundTrip() {
        QTemporaryDir scratch;
        QVERIFY(scratch.isValid());
        const QString history = scratch.filePath("history.json");
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, history, &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QVERIFY(backend.parseSearchJson(results(5), "fixture"));
        QTRY_COMPARE(zone(), "grid");
        const int n = backend.allServices().size();
        const int enabled = backend.services().size();
        press(Qt::Key_Escape);
        press(Qt::Key_Down, enabled + 1);
        press(Qt::Key_Return);
        auto *menu = window->findChild<QObject *>("servicesModal");
        auto *name = window->findChild<QObject *>("serviceName");
        auto *address = window->findChild<QObject *>("serviceAddress");
        QVERIFY(menu && name && address);
        QTRY_VERIFY(menu->property("opened").toBool());
        press(Qt::Key_Down, n + 1);
        const QString title = QStringLiteral("Café & 東京");
        auto type = [this](const QString &value) {
            QKeyEvent text(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, value);
            QCoreApplication::sendEvent(window, &text);
        };
        // Reach every cell using only directional events and Select. Do
        // not call the QML input methods or write to the query property.
        auto choose = [this](QObject *panel, int cell) {
            const int current = panel->property("selection").toInt();
            const int dy = cell / 10 - current / 10;
            const int dx = cell % 10 - current % 10;
            press(dy < 0 ? Qt::Key_Up : Qt::Key_Down, qAbs(dy));
            press(dx < 0 ? Qt::Key_Left : Qt::Key_Right, qAbs(dx));
            QCOMPARE(panel->property("selection").toInt(), cell);
            press(Qt::Key_Return);
        };
        press(Qt::Key_Return);
        QTRY_VERIFY(name->property("opened").toBool());
        QVERIFY(!backend.searchActive());
        type(QString(96, 'a'));
        QCOMPARE(name->property("query").toString().size(), 96);
        type("b");
        QVERIFY(name->property("overLimit").toBool());
        choose(name, 39);
        QVERIFY(name->property("opened").toBool());
        // Clear, Shift, T, V, Next.
        for (int cell : {38, 40, 14, 33, 39}) choose(name, cell);
        QTRY_VERIFY(address->property("opened").toBool());
        QCOMPARE(menu->property("customName").toString(), "TV");
        QVERIFY(name->property("query").toString().isEmpty());
        QVERIFY(!backend.searchActive());
        QCOMPARE(address->property("selection").toInt(), 10);
        QVERIFY(!address->property("shifted").toBool());
        for (int cell : {37, 54, 55, 56, 37, 54, 55, 56}) choose(address, cell);
        QCOMPARE(address->property("query").toString(), "()*!,;");
        choose(address, 38);
        type(QString(8190, 'a'));
        QCOMPARE(address->property("query").toString().size(), 8190);
        choose(address, 1);
        QVERIFY(address->property("overLimit").toBool());
        choose(address, 39);
        QVERIFY(address->property("opened").toBool());
        choose(address, 29);
        QCOMPARE(address->property("query").toString().size(), 8189);
        QVERIFY(!address->property("overLimit").toBool());
        press(Qt::Key_Escape);
        QTRY_VERIFY(!address->property("visible").toBool());
        QVERIFY(address->property("query").toString().isEmpty());
        QCOMPARE(backend.allServices().size(), n);
        const QString endpoint = QStringLiteral("https://[::1]/TV+2");
        for (const bool valid : {false, true}) {
            press(Qt::Key_Return);
            if (!valid) {
                QTRY_VERIFY(name->property("opened").toBool());
                QVERIFY(!name->property("shifted").toBool());
                type(title);
                press(Qt::Key_Return);
            }
            QTRY_VERIFY(address->property("opened").toBool());
            QCOMPARE(menu->property("customName").toString(), title);
            QVERIFY(menu->property("error").toString().isEmpty());
            QVERIFY(address->property("query").toString().isEmpty());
            QVERIFY(!backend.searchActive());
            if (valid) {
                shot("service-address");
                // https:// [::1] / Shift T V + 2
                for (int cell : {25, 14, 14, 19, 21, 41, 42, 42, 50, 41, 41, 0, 51, 42, 37, 14, 33, 52, 1})
                    choose(address, cell);
                QCOMPARE(address->property("query").toString(), endpoint);
                choose(address, 39);
            } else {
                type("file:///unsupported");
                press(Qt::Key_Return);
            }
            QTRY_VERIFY(!address->property("visible").toBool());
            QVERIFY(address->property("query").toString().isEmpty());
            QVERIFY(!backend.searchActive());
            if (!valid) {
                QCOMPARE(backend.allServices().size(), n);
                QVERIFY(!menu->property("error").toString().isEmpty());
                auto *list = menu->findChild<QQuickItem *>("menuList");
                QVERIFY(list);
                const double bottom = (n + 2) * menu->property("rowHeight").toInt();
                QTRY_VERIFY(list->property("contentY").toReal() + list->height() >= bottom - 1);
                shot("service-error");
            }
        }
        QTRY_COMPARE(backend.allServices().size(), n + 1);
        QCOMPARE(backend.services().size(), enabled + 1);
        QCOMPARE(menu->property("row").toInt(), n);
        QCOMPARE(menu->property("column").toInt(), 0);
        QVERIFY(menu->property("error").toString().isEmpty());
        {
            Backend reopened(nullptr, history, &offline);
            QCOMPARE(reopened.services().last().toMap()["name"].toString(), title);
            QCOMPARE(reopened.services().last().toMap()["url"].toString(), endpoint);
        }
        press(Qt::Key_Escape);
        QTRY_VERIFY(!menu->property("visible").toBool());
        press(Qt::Key_Return);
        QTRY_VERIFY(menu->property("opened").toBool());
        QCOMPARE(menu->property("row").toInt(), n);
        QCOMPARE(menu->property("column").toInt(), 0);
        press(Qt::Key_Right, 2);
        press(Qt::Key_Return);
        QVERIFY(!menu->property("confirmId").toString().isEmpty());
        QCOMPARE(backend.allServices().size(), n + 1);
        press(Qt::Key_Left);
        QVERIFY(menu->property("confirmId").toString().isEmpty());
        press(Qt::Key_Right);
        press(Qt::Key_Return);
        shot("service-remove");
        QCOMPARE(backend.allServices().size(), n + 1);
        press(Qt::Key_Return);
        QTRY_COMPARE(backend.allServices().size(), n);
        QCOMPARE(backend.services().size(), enabled);
        QCOMPARE(menu->property("column").toInt(), 0);
        press(Qt::Key_Escape);
        QTRY_VERIFY(!menu->property("visible").toBool());
        QCOMPARE(window->property("railIndex").toInt(), enabled + 1);
        Backend reopened(nullptr, history, &offline);
        QCOMPARE(reopened.allServices().size(), n);
        // A dock switch can dismiss setup between accepting the name and
        // the queued address prompt. No orphan keyboard may interrupt it.
        press(Qt::Key_Return);
        QTRY_VERIFY(menu->property("opened").toBool());
        press(Qt::Key_Down, n + 1);
        press(Qt::Key_Return);
        QTRY_VERIFY(name->property("opened").toBool());
        type(title);
        QKeyEvent submit(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, "\r");
        QCoreApplication::sendEvent(window, &submit);
        QCOMPARE(menu->property("customName").toString(), title);
        QVERIFY(QMetaObject::invokeMethod(menu, "close"));
        QTest::qWait(80);
        QVERIFY(!address->property("visible").toBool());
        QVERIFY(!name->property("visible").toBool());
        QVERIFY(!backend.searchActive());
    }
    void browseDoesNotRequestPlayback() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Backend backend(nullptr, profile.filePath("history.json"), &offline, true);
        // Mirror the live app's warm visitor session without using the network.
        backend.playVideo("abcdefghijk", "Unselected");
        backend.stopPlayback();
        offline.last->succeed("[\"Cg0000000000000000000000000000\"]");
        QVERIFY(backend.parseSearchJson(results(12), "fixture"));
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QCOMPARE(zone(), "grid");
        for (const auto key : {Qt::Key_Right, Qt::Key_Right, Qt::Key_Down, Qt::Key_Left, Qt::Key_Left}) {
            const int before = selected();
            press(key);
            QVERIFY(selected() != before);
            QTest::qWait(510);
        }
        QCOMPARE(offline.playerRequests, 0);
        press(Qt::Key_Return);
        QCOMPARE(offline.playerRequests, 1);
        QVERIFY(backend.resolvingStream());
        press(Qt::Key_Escape);
        QVERIFY(!backend.playing());
    }
    void refusalFocusAndReturn() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Backend backend(nullptr, profile.filePath("history.json"), &offline, true);
        QVERIFY(backend.parseSearchJson(results(12), "fixture"));
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        press(Qt::Key_Right, 2);
        QCOMPARE(selected(), 2);
        for (const int stage : {0, 1, 2, 3}) {
            const auto before = offline.playerRequests;
            press(Qt::Key_Return);
            QVERIFY(backend.resolvingStream());
            if (stage > 0 && offline.last->url().path() == "/sw.js_data")
                offline.last->succeed(R"(["Cg0000000000000000000000000000"])");
            if (stage == 2)
                offline.last->succeed("{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{"
                                      "\"hlsManifestUrl\":\"https://test.invalid/master.m3u8\"}}");
            if (stage == 3) offline.last->succeed(R"({"playabilityStatus":{"status":"LOGIN_REQUIRED","reason":"Sign in to watch."}})");
            else offline.last->refused(stage == 0 ? 429 : 403);
            QVERIFY(backend.streamRefused());
            QVERIFY(window->property("secondaryAction").toBool());
            QVERIFY(window->property("playbackFailed").toBool());
            if (stage == 1) shot("player-refusal");
            QVERIFY(!window->property("watchFocused").toBool());
            press(Qt::Key_Down);
            QCOMPARE(window->property("watchFocused").toBool(), backend.hasWebPlayer());
            if (stage == 1 && backend.hasWebPlayer()) shot("player-watch-action");
            press(Qt::Key_Up);
            QVERIFY(!window->property("watchFocused").toBool());
            QVERIFY(window->property("secondaryAction").toBool());
            press(Qt::Key_Return);
            QTRY_VERIFY(!backend.playing());
            QCOMPARE(offline.playerRequests, before + (stage ? 1 : 0));
            QCOMPARE(selected(), 2);
            QCOMPARE(zone(), "grid");
        }
    }
    void desktopWatchPage() {
        WatchHandler handler;
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Backend backend(nullptr, profile.filePath("history.json"), &offline);
        backend.setYoutubeMode(true);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator, false);
        QVERIFY(backend.watchInBrowser());
        const QUrl canonical("https://www.youtube.com/watch?v=abcdefghijk");
        for (const auto &size : {QSize(1366, 768), QSize(390, 844), QSize(280, 240)}) {
            window->resize(size);
            QTRY_COMPARE(window->size(), size);
            const auto before = handler.opened.size();
            backend.playVideo("https://youtu.be/abcdefghijk?x=private-check#other", "Test");
            if (offline.last->url().path() == "/sw.js_data")
                offline.last->succeed(R"(["Cg0000000000000000000000000000"])");
            offline.last->refused(403);
            QTRY_VERIFY(window->property("watchAvailable").toBool());
            QVERIFY(!window->property("watchFocused").toBool());
            const auto requests = offline.playerRequests;
            auto *action = window->findChild<QQuickItem *>("watchPageAction");
            QTRY_VERIFY(action && action->isVisible());
            const auto bounds = [&] { return action->mapRectToScene(action->boundingRect()); };
            QTRY_VERIFY(action->width() > 100 && window->contentItem()->boundingRect().contains(bounds()));
            QCOMPARE(handler.opened.size(), before);
            press(Qt::Key_Down);
            QVERIFY(window->property("watchFocused").toBool());
            shot(QString("watch-page-%1").arg(size.width()));
            if (size.width() == 1366) press(Qt::Key_Return);
            else QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, bounds().center().toPoint());
            QTRY_VERIFY(!backend.playing());
            QCOMPARE(handler.opened.size(), before + 1);
            QCOMPARE(handler.opened.last(), canonical);
            QCOMPARE(offline.playerRequests, requests);
            backend.openWatchPage();
            QCOMPARE(handler.opened.size(), before + 1);
        }
        backend.playVideo("file:///fixture.mp4", "Local");
        QVERIFY(!backend.youtubeVideo());
        backend.openWatchPage();
        QVERIFY(backend.playing());
        QCOMPARE(handler.opened.size(), 3);
        backend.stopPlayback();
    }
    void desktopConnectionRecovery() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Backend backend(nullptr, profile.filePath("history.json"), &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator, false);
        backend.loadCategory("Trending");
        QVERIFY(offline.last);
        offline.last->tlsFailure();
        QCOMPARE(backend.searchError(), "Can't connect securely to YouTube. Check your network.");
        QVERIFY(backend.searchRetryable());
        shot("desktop-tls");
        press(Qt::Key_Return);
        QVERIFY(backend.searching());
        QCOMPARE(offline.searchRequests, 2);
        offline.last->succeed();
        QCOMPARE(backend.results().size(), 1);
        QVERIFY(backend.searchError().isEmpty());
        QCOMPARE(zone(), "grid");
        backend.playVideo("abcdefghijk", "Fixture");
        QVERIFY(offline.last);
        offline.last->succeed("[\"Cg0000000000000000000000000000\"]");
        QCOMPARE(offline.playerRequests, 1);
        offline.last->tlsFailure();
        QCOMPARE(backend.streamError(), "Can't connect securely to YouTube. Check your network.");
        shot("desktop-playback-tls");
        press(Qt::Key_Return);
        QVERIFY(backend.resolvingStream());
        QVERIFY(backend.streamError().isEmpty());
        offline.last->succeed("[\"Cg0000000000000000000000000000\"]");
        QCOMPARE(offline.playerRequests, 2);
        offline.last->tlsFailure();
        press(Qt::Key_Escape);
        QTRY_VERIFY(!backend.playing());
        QCOMPARE(backend.results().size(), 1);
    }
    void searchAndRecovery() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        // Begin with cold category feeds, even after another test populated Music.
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Backend backend(nullptr, profile.filePath("search.json"), &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QVERIFY(window);
        auto *keyboard = window->findChild<QObject *>("tvSearch");
        QVERIFY(keyboard);
        press(Qt::Key_Slash);
        QTRY_VERIFY(backend.searchActive());
        const QString query = QString::fromUtf8("Q & café + 東京 🚲");
        QKeyEvent text(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, query);
        QCoreApplication::sendEvent(window, &text);
        QCOMPARE(keyboard->property("query").toString(), query);
        QCOMPARE(keyboard->property("selection").toInt(), 39);
        press(Qt::Key_Backspace);
        QCOMPARE(keyboard->property("query").toString(), query.chopped(2));
        QCOMPARE(backend.deleteLastCharacter(QStringLiteral("a👩‍🚀")), "a");
        QCOMPARE(backend.deleteLastCharacter(QStringLiteral("ae\u0301")), "a");
        press(Qt::Key_Escape);
        QTRY_VERIFY(!backend.searchActive());
        QVERIFY(!backend.searching());
        press(Qt::Key_Slash);
        QTRY_VERIFY(backend.searchActive());
        QObject host;
        TvActivationAdaptor remote(&host, &backend, QDBusConnection("isolated-tv-ui"));
        const auto phone = QDBusMessage::createMethodCall(":1.2", "/", "test.remote", "Insert");
        const uint session = remote.searchSession();
        QVERIFY(session);
        QVERIFY(remote.RemoteEditing(session, true, phone));
        QTRY_VERIFY(keyboard->property("remoteEditing").toBool());
        shot("compact-search");
        QVERIFY(remote.SearchText(session, query, true, phone));
        QTRY_VERIFY(!backend.searchActive());
        QVERIFY(!remote.SearchText(session, "stale", true, phone));
        QVERIFY(backend.searching());
        shot("loading");
        offline.last->fail();
        QVERIFY(!backend.searchError().isEmpty());
        QCOMPARE(zone(), "hero");
        shot("network-error");
        press(Qt::Key_Return);
        QTRY_VERIFY(backend.searching());
        QVERIFY(backend.searchError().isEmpty());
        offline.last->succeed();
        QTRY_COMPARE(zone(), "grid");
        QCOMPARE(backend.results().size(), 1);
        press(Qt::Key_Slash);
        QTRY_VERIFY(backend.searchActive());
        QCOMPARE(keyboard->property("query").toString(), query);
        QTest::keyClick(window, Qt::Key_A);
        press(Qt::Key_Return);
        QTRY_VERIFY(backend.searching());
        offline.last->succeed();
        QTRY_COMPARE(backend.results().size(), 1);
        QTRY_COMPARE(zone(), "grid");
        QVERIFY(backend.searchError().isEmpty());
        QCOMPARE(selected(), 0);
        // Exercise all public category chips. A failed request must not show
        // the last successful query as a result for another category.
        for (const auto &name : {"Trending", "Tech", "Music", "Gaming", "News", "Science"}) {
            press(Qt::Key_Up);
            QCOMPARE(zone(), "categories");
            if (QString(name) != "Trending") press(Qt::Key_Right);
            press(Qt::Key_Return);
            QCOMPARE(backend.activeCategory(), QString(name));
            QVERIFY(backend.searching());
            QVERIFY(backend.results().isEmpty());
            offline.last->succeed();
            QTRY_COMPARE(zone(), "grid");
            QCOMPARE(selected(), 0);
        }
        // A later launch can use the matching category even while offline.
        Backend reopened(nullptr, profile.filePath("search.json"), &offline);
        reopened.loadCategory("Music");
        QVERIFY(reopened.searching());
        QCOMPARE(reopened.results().size(), 1);
        offline.last->fail();
        QCOMPARE(reopened.results().size(), 1);
        QVERIFY(!reopened.searchError().isEmpty());
        reopened.searchYouTube("uncached");
        QVERIFY(reopened.results().isEmpty());
    }
    void historyProtection() {
        QTemporaryDir temp;
        const auto path = temp.filePath("history.json");
        const auto original = QJsonDocument(clips).toJson();
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(original), original.size());
        file.close();
        Offline offline;
        {
            Backend backend(nullptr, path, &offline);
            backend.playVideo("https://www.youtube.com/watch?v=abcdefghijk", "Not loaded");
            backend.stopPlayback();
            QCOMPARE(backend.history().size(), clips.size());
        }
        const auto old = qgetenv("STREAMHUB_BENCH_FILE");
        qputenv("STREAMHUB_BENCH_FILE", "/tmp/example.mp4");
        {
            Backend backend(nullptr, path, &offline);
            if (old.isNull()) qunsetenv("STREAMHUB_BENCH_FILE");
            else qputenv("STREAMHUB_BENCH_FILE", old);
            QVERIFY(backend.benchmarkMode());
            backend.playVideo("file:///tmp/example.mp4", "Benchmark");
            backend.recordProgress(7, 18);
            backend.stopPlayback();
            QVERIFY(backend.history().isEmpty());
        }
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), original);
    }
    void navigationTiming() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, dir.filePath("timing.json"), &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QVERIFY(window);
        QVERIFY(backend.parseSearchJson(results(5), "demo"));
        QTRY_COMPARE(zone(), "grid");
        QTest::qWait(175);
        QElapsedTimer clock;
        clock.start();
        QSemaphore swapped;
        std::atomic<qint64> stamp{-1};
        // In the single-threaded test renderer the next swap after this
        // key event contains the new focus. Measure before the polling wait.
        QObject observer;
        auto connection = connect(window, &QQuickWindow::frameSwapped, &observer, [&] {
            qint64 waiting = 0;
            if (stamp.compare_exchange_strong(waiting, clock.nsecsElapsed()))
                swapped.release();
        }, Qt::DirectConnection);
        QList<double> times;
        QImage previous = window->grabWindow();
        for (int i = 0; i < 20; ++i) {
            clock.start();
            stamp = 0;
            press(i % 2 ? Qt::Key_Left : Qt::Key_Right);
            QCOMPARE(selected(), i % 2 ? 0 : 1);
            QTRY_VERIFY_WITH_TIMEOUT(swapped.available(), 1500);
            swapped.acquire();
            times.append(stamp.load() / 1e6);
            const QImage frame = window->grabWindow();
            QVERIFY(!frame.isNull() && frame != previous);
            previous = frame;
        }
        disconnect(connection);
        std::sort(times.begin(), times.end());
        qInfo() << "local Qt key to next swap in ms, median" << (times[9]+times[10])/2
                << "p95" << times[18] << "max" << times[19];
    }
    void desktopAndTvModes() {
        if (qEnvironmentVariableIsEmpty("TV_TEST_CLIP")) QSKIP("Requires the EGL playback fixture");
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, dir.filePath("modes.json"), &offline);
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors) warnings << error.toString();
        });
        load(engine, backend, theme, translator);
        QVERIFY(window);
        backend.setTvMode(false);
        QTRY_COMPARE(window->size(), QSize(1280, 720));
        auto *services = window->findChild<QObject *>("servicesModal");
        QVERIFY(services);
        QVERIFY(QMetaObject::invokeMethod(services, "open"));
        QTRY_VERIFY(services->property("opened").toBool());
        shot("desktop-services");
        press(Qt::Key_Escape);
        QTRY_VERIFY(!services->property("visible").toBool());
        press(Qt::Key_C);
        auto *control = window->findChild<QObject *>("controlCenter");
        QVERIFY(control);
        QTRY_VERIFY(control->property("opened").toBool());
        press(Qt::Key_Escape);
        QTRY_VERIFY(!control->property("visible").toBool());
        backend.playVideo(QUrl::fromLocalFile(qEnvironmentVariable("TV_TEST_CLIP")).toString(), "Desktop test");
        auto *p = window->findChild<MpvItem *>();
        QVERIFY(p);
        QTRY_VERIFY(p->loaded() && p->position() > .25);
        QTRY_VERIFY(window->findChild<QObject *>("desktopPlayback"));
        shot("desktop-playing");
        press(Qt::Key_Space);
        QTRY_VERIFY(p->paused());
        backend.setTvMode(true);
        QTRY_VERIFY(!window->findChild<QObject *>("desktopPlayback"));
        QVERIFY(p->loaded() && p->paused());
        press(Qt::Key_Return);
        QTRY_VERIFY(!p->paused());
        press(Qt::Key_Escape);
        QTRY_VERIFY(!backend.playing());
        if (!warnings.isEmpty()) qWarning().noquote() << warnings.join('\n');
        QVERIFY(warnings.isEmpty());
    }
    void queuedPlaybackReplacement_data() {
        QTest::addColumn<bool>("failed");
        QTest::newRow("failed-then-slow") << true;
        QTest::newRow("loaded-then-slow") << false;
    }
    void queuedPlaybackReplacement() {
        const auto clip = qEnvironmentVariable("TV_TEST_CLIP");
        if (clip.isEmpty()) QSKIP("Requires the EGL playback fixture");
        QFETCH(bool, failed);
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, profile.filePath("history.json"), &offline, true);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        const auto media = QUrl::fromLocalFile(clip).toString();
        backend.playVideo(media, "First");
        auto *player = window->findChild<MpvItem *>();
        QTRY_VERIFY(player && player->loaded() && player->position() > .25);
        player->stop();
        QSignalSpy loadChanges(player, &MpvItem::loadedChanged);
        QSignalSpy errors(player, &MpvItem::playbackError);
        QSignalSpy ended(player, &MpvItem::playbackEnded);
        QTcpServer slow;
        QVERIFY(slow.listen(QHostAddress::LocalHost, 0));

        // Simulate a busy GUI. The outgoing video's events are queued in
        // libmpv while the viewer stops and selects the next item.
        player->loadUrl(failed ? QUrl::fromLocalFile(profile.filePath("missing.mp4")).toString() : media);
        QTest::qSleep(150);
        player->stop();
        player->loadUrl(QString("http://127.0.0.1:%1/slow").arg(slow.serverPort()));
        QTRY_VERIFY(slow.hasPendingConnections());
        auto *socket = slow.nextPendingConnection();
        QTRY_VERIFY(socket->peek(16384).contains("\r\n\r\n"));
        QTest::qWait(160);
        QCOMPARE(errors.size(), 0);
        QCOMPARE(loadChanges.size(), 0);
        QCOMPARE(ended.size(), 0);
        QVERIFY(player->buffering());
        socket->write("HTTP/1.1 403 Refused\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        socket->disconnectFromHost();
        QTRY_COMPARE(errors.size(), 1);
        QVERIFY(errors.first().first().toString().contains("403"));
        QVERIFY(!player->buffering());

        // A real playlist redirect can change the entry ID mid-load.
        QFile redirect(profile.filePath("redirect.m3u"));
        QVERIFY(redirect.open(QIODevice::WriteOnly));
        redirect.write("#EXTM3U\n" + clip.toUtf8() + "\n");
        redirect.close();
        player->loadUrl(QUrl::fromLocalFile(redirect.fileName()).toString());
        QTRY_VERIFY(player->loaded() && player->position() > .25);
        QCOMPARE(errors.size(), 1);
        QCOMPARE(ended.size(), 0);
        backend.stopPlayback();
    }
    void refreshFailedStart() {
        if (qEnvironmentVariableIsEmpty("TV_TEST_CLIP")) QSKIP("Requires the EGL playback fixture");
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, profile.filePath("history.json"), &offline, true);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        const auto missing = profile.filePath("missing.mp4");

        // mpv must really fail to open the first file. The second manifest
        // reuses the same visitor and preserves the requested resume point.
        backend.playVideo("abcdefghijk", "Transient", {}, {}, 7);
        const auto selected = backend.selectedAt();
        loadFixture(offline, backend, {}, missing);
        QTRY_VERIFY(backend.resolvingStream());
        QCOMPARE(backend.selectedAt(), selected);
        QVERIFY(offline.last->url().path().endsWith("/player"));
        QVERIFY(!window->property("playbackFailed").toBool());
        loadFixture(offline, backend);
        auto *player = window->findChild<MpvItem *>();
        QVERIFY(player);
        QTRY_VERIFY(player->loaded() && player->position() >= 6.7);
        QVERIFY(!backend.refreshFailedStart());
        backend.stopPlayback();

        // A second failure exposes Retry and Back, with no polling loop.
        backend.playVideo("12345678901", "Still offline");
        loadFixture(offline, backend, {}, missing);
        QTRY_VERIFY(backend.resolvingStream());
        loadFixture(offline, backend, {}, missing);
        QTRY_VERIFY(window->property("playbackFailed").toBool());
        QVERIFY(!backend.resolvingStream());
        QVERIFY(!backend.refreshFailedStart());
        press(Qt::Key_Return);
        QTRY_VERIFY(backend.resolvingStream());
        loadFixture(offline, backend);
        player = window->findChild<MpvItem *>();
        QTRY_VERIFY(player && player->loaded() && !window->property("playbackFailed").toBool());
        backend.stopPlayback();

        backend.playVideo("98765432100", "Cancel while refreshing");
        loadFixture(offline, backend, {}, missing);
        QTRY_VERIFY(backend.resolvingStream());
        QPointer<Pending> pending = offline.last;
        press(Qt::Key_Escape);
        QVERIFY(!pending || pending->isFinished());
        QVERIFY(!backend.playing());
        QVERIFY(!backend.refreshFailedStart());
    }
    void mediaServerRefusal() {
        if (qEnvironmentVariableIsEmpty("TV_TEST_CLIP")) QSKIP("Requires the EGL playback fixture");
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, profile.filePath("history.json"), &offline, true);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        int status = 403;
        int replies = 0;
        int previousRequests = offline.playerRequests;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, &server, [&, socket] {
                if (!socket->peek(16384).contains("\r\n\r\n")) return;
                socket->readAll();
                ++replies;
                socket->write("HTTP/1.1 " + QByteArray::number(status)
                    + " Refused\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                socket->disconnectFromHost();
            });
        });
        for (const int code : {403, 429, 401, 451, 407}) {
            status = code;
            const int previous = replies;
            backend.playVideo("abcdefghijk", "Unavailable");
            loadFixture(offline, backend, {}, {}, server.serverPort());
            QTRY_VERIFY_WITH_TIMEOUT(window->property("playbackFailed").toBool(), 5000);
            QVERIFY(replies > previous);
            QCOMPARE(offline.playerRequests, previousRequests + 1);
            ++previousRequests;
            const auto message = window->property("playerErrorText").toString();
            QVERIFY(message.contains(QString::number(code)));
            QVERIFY(!message.contains("127.0.0.1"));
            QVERIFY(!message.contains("private-check"));
            QVERIFY(!backend.resolvingStream());
            QVERIFY(!backend.refreshFailedStart());
            if (status == 403) {
                shot("access-refused");
                backend.setTvMode(false);
                QTRY_VERIFY(window->findChild<QQuickItem *>("desktopPlayback"));
                auto *controls = window->findChild<QQuickItem *>("desktopPlayback");
                QVERIFY(QMetaObject::invokeMethod(window, "wakeOsd"));
                QTest::qWait(250);
                shot("desktop-refused");
                // Clicking where the quality button was must not retry a refusal.
                QQuickItem *label = nullptr;
                for (auto *child : controls->findChildren<QQuickItem *>()) {
                    if (child->property("text").toString() == "720p") label = child;
                }
                QVERIFY(label);
                const QPoint point = label->mapToScene(label->boundingRect().center()).toPoint();
                QVERIFY(window->contentItem()->contains(point));
                QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point);
                QCOMPARE(offline.playerRequests, previousRequests);
                QVERIFY(!controls->isVisible());
                backend.setTvMode(true);
            }
            if (status == 429) shot("rate-limit");
            QVERIFY(window->property("secondaryAction").toBool());
            press(Qt::Key_Return);
            QTRY_VERIFY(!backend.playing());
        }
        // The video is valid. An independent audio refusal must surface once
        // without turning a playable picture into an error or a retry loop.
        const auto clip = qEnvironmentVariable("TV_TEST_CLIP");
        const QString blocked = QString("http://127.0.0.1:%1/audio?token=private-check").arg(server.serverPort());
        for (const int code : {403, 429}) {
            status = code;
            const int previous = replies;
            const int manifests = offline.playerRequests;
            backend.playVideo(code == 403 ? "12345678901" : "98765432100", "Split tracks");
            loadFixture(offline, backend, {}, clip, 0, blocked, 3600);
            auto *player = window->findChild<MpvItem *>();
            QVERIFY(player);
            QTRY_VERIFY(player->loaded() && player->position() > .25);
            QVERIFY(replies > previous);
            QVERIFY(!window->property("playbackFailed").toBool());
            QCOMPARE(offline.playerRequests, manifests + 1);
            QCOMPARE(window->property("hudText").toString(), QString("Audio track unavailable"));
            if (code == 403) shot("missing-audio");
            press(Qt::Key_Escape);
            QTRY_VERIFY(!backend.playing());
        }

        // Valid silent PCM still has a real track, even on a seat without an
        // audio sink. Do not infer a network failure from output availability.
        QFile wave(profile.filePath("silent.wav"));
        QVERIFY(wave.open(QIODevice::WriteOnly));
        QDataStream wav(&wave);
        wav.setByteOrder(QDataStream::LittleEndian);
        wav.writeRawData("RIFF", 4);
        wav << quint32(64036);
        wav.writeRawData("WAVEfmt ", 8);
        wav << quint32(16) << quint16(1) << quint16(1) << quint32(8000) << quint32(16000)
            << quint16(2) << quint16(16);
        wav.writeRawData("data", 4);
        wav << quint32(64000);
        QCOMPARE(wave.write(QByteArray(64000, 0)), qint64(64000));
        wave.close();
        // A manual reselection should request new tracks instead of reopening
        // the previous hour-long manifest whose audio was refused.
        const auto beforeReplay = offline.playerRequests;
        {
            QSignalBlocker block(&backend);
            backend.playVideo("12345678901", "Valid split");
        }
        QCOMPARE(offline.playerRequests, beforeReplay + 1);
        emit backend.playingChanged();
        loadFixture(offline, backend, {}, clip, 0, QUrl::fromLocalFile(wave.fileName()).toString());
        auto *player = window->findChild<MpvItem *>();
        QVERIFY(player);
        QTRY_VERIFY(player->loaded() && player->position() > .3);
        QVERIFY(window->property("hudText").toString().isEmpty());
        int64_t trackCount = 0;
        QVERIFY(mpv_get_property(player->mpvHandle(), "track-list/count", MPV_FORMAT_INT64, &trackCount) >= 0);
        QCOMPARE(trackCount, 2);
        press(Qt::Key_Escape);
        QTRY_VERIFY(!backend.playing());

        // Preserve the seek on the working track before a failed replacement
        // clears libmpv's position. Back must leave a usable resume item.
        status = 403;
        backend.playVideo("localtest12", "Quality change");
        loadFixture(offline, backend);
        player = window->findChild<MpvItem *>();
        QVERIFY(player);
        QTRY_VERIFY(player->loaded() && player->position() > .25);
        player->togglePause();
        QTRY_VERIFY(player->paused());
        player->seekAbsolute(9);
        QTRY_VERIFY(std::abs(player->position() - 9) < .5);
        backend.setPreferredQuality(360, player->position());
        QVERIFY(backend.resolvingStream());
        loadFixture(offline, backend, {}, {}, server.serverPort());
        QTRY_VERIFY(window->property("playbackFailed").toBool());
        press(Qt::Key_Escape);
        QTRY_VERIFY(!backend.playing());
        Backend reopened(nullptr, profile.filePath("history.json"), &offline, true);
        QVERIFY(!reopened.history().isEmpty());
        const auto recent = reopened.history().first().toMap();
        QCOMPARE(recent.value("title").toString(), QString("Quality change"));
        QVERIFY(std::abs(recent.value("position").toDouble() - 9) < .5);
    }
    void retryAndMenuResume() {
        const auto clip = qEnvironmentVariable("TV_TEST_CLIP");
        if (clip.isEmpty()) QSKIP("Requires the EGL playback fixture");
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, dir.filePath("retry.json"), &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QVERIFY(window);
        press(Qt::Key_Slash);
        QTRY_VERIFY(backend.searchActive());
        backend.playVideo(QUrl::fromLocalFile(clip).toString(), "Studio test");
        QTRY_VERIFY(!backend.searchActive());
        QTRY_VERIFY(!window->property("typing").toBool());
        auto *p = window->findChild<MpvItem *>();
        QVERIFY(p);
        QTRY_VERIFY(p->loaded() && p->position() > .25 && p->seekable());
        press(Qt::Key_Return);
        QTRY_VERIFY(p->paused());
        QTest::qWait(3300);
        press(Qt::Key_Down);
        auto *options = window->findChild<QObject *>("playbackOptions");
        QVERIFY(options);
        QTRY_VERIFY(options->property("opened").toBool());
        press(Qt::Key_Return);
        QTRY_VERIFY(!p->paused());
        QTRY_VERIFY_WITH_TIMEOUT(!window->property("osdVisible").toBool(), 4500);
        p->seekAbsolute(8);
        QTRY_VERIFY(p->position() > 7.7);
        // Inject the error signal, then exercise the real retry, libmpv
        // file reload and seek. The test does not interrupt host networking.
        emit p->playbackError("synthetic interruption");
        QTRY_VERIFY(window->property("playbackFailed").toBool());
        press(Qt::Key_Return);
        QVERIFY(backend.currentResumePosition() >= 7.7);
        QTRY_VERIFY_WITH_TIMEOUT(p->loaded() && p->position() > 7, 5000);
        QVERIFY(!window->property("playbackFailed").toBool());
        press(Qt::Key_Escape);
        QVERIFY(!backend.playing());
    }
    void sameQualityKeepsBuffer() {
        const auto clip = qEnvironmentVariable("TV_TEST_CLIP");
        if (clip.isEmpty()) QSKIP("Requires the EGL playback fixture");
        Offline offline;
        Backend backend(nullptr, dir.filePath("same-quality.json"), &offline, true);
        backend.setSponsorBlockEnabled(false);
        backend.playVideo("abcdefghijk", "Same track");
        QVERIFY(offline.last);
        if (offline.last->url().path() == "/sw.js_data")
            offline.last->succeed("[\"Cg0000000000000000000000000000\"]");
        QVERIFY(offline.last->url().path().endsWith("/player"));
        const QByteArray tracks = R"({"playabilityStatus":{"status":"OK"},"streamingData":{
            "expiresInSeconds":"12","formats":[{"height":720,"url":"https://test.invalid/first"}]}})";
        offline.last->succeed(tracks);
        QCOMPARE(backend.currentQuality(), 720);

        // Only the local file reaches libmpv. Observe the signal that normally
        // replaces it in Main.qml, including after a fresh manifest lookup.
        QQuickWindow view;
        view.resize(640, 360);
        MpvItem player(view.contentItem());
        player.setSize(view.size());
        backend.attachPlayer(&player);
        view.show();
        player.loadDirectStream(QUrl::fromLocalFile(clip).toString());
        QTRY_VERIFY(player.loaded() && player.position() > .25);
        QSignalSpy replacements(&backend, &Backend::streamReady);
        for (int quality : {720, 0}) {
            backend.setPreferredQuality(quality, player.position());
            QVERIFY(backend.resolvingStream());
            offline.last->succeed(tracks);
            QVERIFY(!backend.resolvingStream());
            QCOMPARE(backend.preferredQuality(), quality);
            QCOMPARE(replacements.count(), 0);
            QCOMPARE(backend.currentResumePosition(), 0.);
        }
        // The same resolution can carry a different frame rate or codec.
        backend.setPreferredQuality(720, player.position());
        offline.last->succeed(QByteArray(tracks).replace("/first", "/second").replace("12", "7200"));
        QCOMPARE(replacements.count(), 1);
        QCOMPARE(backend.currentVideoStreamUrl(), QString("https://test.invalid/second"));
        // Returning to Auto from the cached response should also keep playing.
        const double resume = backend.currentResumePosition();
        QTRY_VERIFY(player.position() > resume + .25);
        backend.setPreferredQuality(0, player.position());
        QVERIFY(!backend.resolvingStream());
        QCOMPARE(backend.preferredQuality(), 0);
        QCOMPARE(backend.currentResumePosition(), resume);
        QCOMPARE(replacements.count(), 1);
        backend.stopPlayback();
    }
    void qualityRetainsPlaybackState() {
        if (qEnvironmentVariableIsEmpty("TV_TEST_CLIP")) QSKIP("Requires the EGL playback fixture");
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, dir.filePath("quality.json"), &offline, true);
        backend.setSponsorBlockEnabled(false);
        QFile file(dir.filePath("quality.vtt"));
        QVERIFY(file.open(QFile::WriteOnly));
        file.write("WEBVTT\n\n00:00.000 --> 00:17.500\nQuality change\n\n");
        file.close();
        const auto captions = QUrl::fromLocalFile(file.fileName()).toString();
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        backend.playVideo("abcdefghijk", "First");
        loadFixture(offline, backend, captions);
        auto *p = window->findChild<MpvItem *>();
        QVERIFY(p);
        QTRY_VERIFY(p->loaded() && p->position() > .25);
        p->togglePause();
        QTRY_VERIFY(p->paused());
        p->toggleSubtitles();
        auto active = [p] {
            int64_t track = 0;
            return p->loaded() && p->subtitlesEnabled()
                && mpv_get_property(p->mpvHandle(), "sid", MPV_FORMAT_INT64, &track) >= 0 && track > 0;
        };
        QTRY_VERIFY(active());
        for (const auto pos : {1.8, 15.0}) {
            p->seekAbsolute(pos);
            QTRY_VERIFY(std::abs(p->position() - pos) < .4);
            const auto height = backend.currentQuality() == 720 ? 360 : 720;
            backend.setPreferredQuality(height, p->position());
            QVERIFY(backend.resolvingStream());
            loadFixture(offline, backend, captions);
            QCOMPARE(backend.currentQuality(), height);
            QTRY_VERIFY(p->loaded() && p->paused() && std::abs(p->position() - pos) < .5);
            QTRY_VERIFY(active());
        }
        // An unrelated video must not fetch captions before user action.
        backend.playVideo("12345678901", "Second");
        loadFixture(offline, backend, captions);
        QTRY_VERIFY(p->loaded() && p->captionsAvailable());
        QVERIFY(!p->subtitlesEnabled());
        press(Qt::Key_Escape);
    }
    void qualityRefreshFailure() {
        if (qEnvironmentVariableIsEmpty("TV_TEST_CLIP")) QSKIP("Requires the EGL playback fixture");
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, dir.filePath("refresh.json"), &offline);
        backend.setSponsorBlockEnabled(false);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QVERIFY(window);
        backend.playVideo("abcdefghijk", "Studio test");
        loadFixture(offline, backend);
        auto *p = window->findChild<MpvItem *>();
        QVERIFY(p);
        QTRY_VERIFY(p->loaded() && p->position() > .25);
        QCOMPARE(backend.currentQuality(), 720);
        const auto before = p->position();
        press(Qt::Key_Down);
        auto *options = window->findChild<QObject *>("playbackOptions");
        QVERIFY(options);
        QTRY_VERIFY(options->property("opened").toBool());
        press(Qt::Key_Down, 2);
        press(Qt::Key_Right, 2);
        shot("quality");
        press(Qt::Key_Return);
        QCOMPARE(backend.preferredQuality(), 360);
        QVERIFY(backend.resolvingStream());
        offline.last->fail();
        QTRY_VERIFY(!backend.resolvingStream());
        QVERIFY(!window->property("playbackFailed").toBool());
        QCOMPARE(backend.preferredQuality(), 0);
        QCOMPARE(backend.currentQuality(), 720);
        QCOMPARE(backend.availableQualities().size(), 2);
        QTRY_VERIFY(p->loaded() && p->position() > before + .5);
        press(Qt::Key_Escape);
    }
    void queueControls() {
        if (qEnvironmentVariableIsEmpty("TV_TEST_CLIP")) QSKIP("Requires the EGL test platform");
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, dir.filePath("queue.json"), &offline);
        backend.setSponsorBlockEnabled(false);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QVERIFY(window);
        QVERIFY(backend.parseSearchJson(results(3), "demo"));
        QTRY_COMPARE(zone(), "grid");
        press(Qt::Key_Return);
        auto *player = window->findChild<MpvItem *>();
        QVERIFY(player);
        loadFixture(offline, backend);
        QTRY_VERIFY(player->loaded() && player->duration() > 16);
        QCOMPARE(backend.playbackControls(), 19u);
        player->seekAbsolute(17.5);
        QTRY_COMPARE(window->property("upNextCountdown").toInt(), 5);
        shot("up-next");
        backend.setTvMode(false);
        QTRY_VERIFY(window->findChild<QQuickItem *>("desktopPlayback"));
        QVERIFY(!window->findChild<QQuickItem *>("desktopPlayback")->isVisible());
        backend.setTvMode(true);
        press(Qt::Key_Return);
        QCOMPARE(backend.currentUrl(), clips[1].toObject()["url"].toString());
        QCOMPARE(selected(), 1);
        QTRY_COMPARE(window->property("upNextCountdown").toInt(), 0);
        loadFixture(offline, backend);
        QTRY_VERIFY(player->loaded() && player->duration() > 16);
        QCOMPARE(backend.playbackControls(), 27u);
        player->seekAbsolute(17.5);
        QTRY_COMPARE(window->property("upNextCountdown").toInt(), 5);
        press(Qt::Key_Right);
        QVERIFY(window->property("secondaryAction").toBool());
        press(Qt::Key_Return);
        QTRY_VERIFY(!backend.playing());
        QCOMPARE(selected(), 1);
    }
    void captionsAndResume() {
        const auto clip = qEnvironmentVariable("TV_TEST_CLIP");
        if (clip.isEmpty()) QSKIP("Requires the EGL playback fixture");
        const auto url = QUrl::fromLocalFile(clip).toString();
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, dir.filePath("captions.json"), &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QVERIFY(window);
        backend.playVideo(url, "Resume", {}, {}, 7);
        QPointer<MpvItem> player = window->findChild<MpvItem *>();
        QVERIFY(player);
        QTRY_VERIFY_WITH_TIMEOUT(player->loaded() && player->position() >= 6.5, 6000);
        QVERIFY(player->position() < 10);
        press(Qt::Key_Escape);
        QTRY_VERIFY(!backend.playing());
        QVERIFY(!backend.history().isEmpty());
        QVERIFY(backend.history().first().toMap()["position"].toDouble() >= 6.5);
        backend.playVideo(url, "Captions");
        player = window->findChild<MpvItem *>();
        QVERIFY(player);
        QTRY_VERIFY_WITH_TIMEOUT(player->loaded(), 5000);
        QVERIFY(!player->captionsAvailable());
        press(Qt::Key_S);
        QVERIFY(!player->subtitlesEnabled());
        QFile vtt(dir.filePath("sample.vtt"));
        QVERIFY(vtt.open(QIODevice::WriteOnly));
        QVERIFY(vtt.write("WEBVTT\n\n00:00.000 --> 00:17.500\nStreamHub caption check\n\n") > 0);
        vtt.close();
        player->loadDirectStream(url, {}, QUrl::fromLocalFile(vtt.fileName()).toString(), 0, 1080);
        QTRY_VERIFY_WITH_TIMEOUT(player->loaded() && player->position() > .5, 5000);
        int initial = -1;
        double ahead = -1;
        QVERIFY(mpv_get_property(player->mpvHandle(), "cache-pause-initial", MPV_FORMAT_FLAG, &initial) >= 0);
        QCOMPARE(initial, 1);
        QVERIFY(mpv_get_property(player->mpvHandle(), "cache-secs", MPV_FORMAT_DOUBLE, &ahead) >= 0);
        QCOMPARE(ahead, 45.);
        int donate = -1;
        QVERIFY(mpv_get_property(player->mpvHandle(), "demuxer-donate-buffer", MPV_FORMAT_FLAG, &donate) >= 0);
        QCOMPARE(donate, 0);
        QVERIFY(player->captionsAvailable());
        QVERIFY(backend.playbackControls() & 4);
        // Keep a slow software-rendered run from reaching EOF during the menu checks.
        player->togglePause();
        QTRY_VERIFY(player && player->paused());
        auto visible = [player] {
            if (!player || !player->mpvHandle()) return false;
            int flag = 0;
            int64_t id = 0;
            return mpv_get_property(player->mpvHandle(), "sid", MPV_FORMAT_INT64, &id) >= 0 && id > 0 &&
                mpv_get_property(player->mpvHandle(), "sub-visibility", MPV_FORMAT_FLAG, &flag) >= 0 && flag;
        };
        press(Qt::Key_S);
        QTRY_VERIFY_WITH_TIMEOUT(visible() && player->subtitlesEnabled(), 4000);
        QTRY_VERIFY(player->captionInset());
        auto subPosition = [player] {
            double position = -1;
            if (!player || !player->mpvHandle()) return position;
            mpv_get_property(player->mpvHandle(), "sub-pos", MPV_FORMAT_DOUBLE, &position);
            return position;
        };
        QTRY_COMPARE(subPosition(), 80.);
        shot("captions");
        press(Qt::Key_S);
        QTRY_VERIFY(player && !visible() && !player->subtitlesEnabled());
        QTRY_COMPARE(subPosition(), 100.);
        press(Qt::Key_Down);
        auto *transport = window->findChild<QObject *>("playbackOptions");
        QVERIFY(transport);
        QTRY_VERIFY(transport->property("opened").toBool());
        QVERIFY(backend.playbackControls() & 4);
        press(Qt::Key_S);
        QTRY_VERIFY(visible() && player->subtitlesEnabled());
        press(Qt::Key_S);
        QTRY_VERIFY(player && !visible() && !player->subtitlesEnabled());
        QVERIFY(transport->property("opened").toBool());
        press(Qt::Key_Escape);
        QTRY_VERIFY(!transport->property("opened").toBool());
        QVERIFY(player && player->loaded());
        player->togglePause();
        QTRY_VERIFY(player && !player->paused());
        player->loadDirectStream(url, {}, QUrl::fromLocalFile(dir.filePath("missing.vtt")).toString());
        QTRY_VERIFY_WITH_TIMEOUT(player->loaded() && player->position() > .5, 5000);
        QVERIFY(mpv_get_property(player->mpvHandle(), "cache-pause-initial", MPV_FORMAT_FLAG, &initial) >= 0);
        QCOMPARE(initial, 0);
        press(Qt::Key_S);
        QTRY_VERIFY_WITH_TIMEOUT(!player->subtitlesEnabled() && !player->captionsAvailable(), 3000);
        QVERIFY(!(backend.playbackControls() & 4));
        QVERIFY(player->loaded());
        press(Qt::Key_Escape);
    }
    void fileLocalTiming() {
        if (qEnvironmentVariableIsEmpty("TV_TIMING_60"))
            QSKIP("Run bin/test-headless timing on x86-64 Wayland with VA-API copy");
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, dir.filePath("timing.json"), &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QVERIFY(window);
        QPointer<MpvItem> player;
        double original = -1;
        for (const int fps : {60, 25, 60}) {
            const auto path = qEnvironmentVariable(fps == 25 ? "TV_TIMING_25" : "TV_TIMING_60");
            QVERIFY(QFileInfo(path).isFile());
            backend.playVideo(QUrl::fromLocalFile(path).toString(), "Timing fixture");
            QTRY_VERIFY(backend.playing());
            if (original < 0) player = window->findChild<MpvItem *>();
            QVERIFY(player);
            QCOMPARE(player.data(), window->findChild<MpvItem *>());
            auto *mpv = player->mpvHandle();
            QVERIFY(mpv);
            auto number = [mpv](const char *name) {
                double value = -1;
                return mpv_get_property(mpv, name, MPV_FORMAT_DOUBLE, &value) >= 0 ? value : -1.;
            };
            QTRY_VERIFY_WITH_TIMEOUT(player->loaded() && player->position() >= .75 &&
                                     qAbs(number("container-fps") - fps) < .1, 6000);
            char *name = mpv_get_property_string(mpv, "hwdec-current");
            const QByteArray decoder(name);
            mpv_free(name);
            QCOMPARE(decoder, QByteArray("vaapi-copy"));
            const double lead = number("video-timing-offset");
            qInfo() << fps << "fps, render lead in ms" << lead * 1000;
            if (original < 0) {
                QVERIFY(lead > 0 && !qFuzzyCompare(lead, .020));
                original = lead;
            }
            QCOMPARE(lead, fps == 25 ? .020 : original);
        }
        press(Qt::Key_Escape);
        QTRY_VERIFY(!backend.playing());
        QTRY_VERIFY(player.isNull());
    }
    void playbackCycles() {
        const int cycles = qEnvironmentVariableIntValue("TV_PLAY_CYCLES");
        if (!cycles) QSKIP("Run the repeated playback test on an isolated Wayland seat");
        QVERIFY(cycles >= 2 && cycles <= 100);
        const bool reuse = qEnvironmentVariableIsSet("TV_REUSE_PLAYER");
        const auto clip = qEnvironmentVariable("TV_TEST_CLIP");
        QVERIFY(QFileInfo(clip).isFile());
        const auto url = QUrl::fromLocalFile(clip).toString();
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, dir.filePath("cycles.json"), &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QVERIFY(window);
        QVERIFY(backend.parseSearchJson(results(5), "demo"));
        press(Qt::Key_Right);
        QCOMPARE(selected(), 1);
        auto sample = [](int cycle, const char *stage) {
            std::fprintf(stderr, "tv-cycle %d %s\n", cycle, stage);
            std::fflush(stderr);
            QVERIFY(std::getc(stdin) == '1'); // Wait for the sampler before changing state.
        };
        QPointer<MpvItem> player;
        for (int i = 1; i <= cycles; ++i) {
            backend.playVideo(url, "Repeat", "StreamHub");
            QTRY_VERIFY(backend.playing());
            if (reuse && i > 1) {
                QVERIFY(player);
                QCOMPARE(player.data(), window->findChild<MpvItem *>());
            } else player = window->findChild<MpvItem *>();
            QVERIFY(player);
            QTRY_VERIFY_WITH_TIMEOUT(player->loaded() && player->position() >= 1, 6000);
            sample(i, "playing");
            if (reuse && i < cycles) continue;
            press(Qt::Key_Escape);
            QTRY_VERIFY(!backend.playing());
            QTRY_VERIFY(player.isNull());
            QTest::qWait(1000);
            QCOMPARE(selected(), 1);
            QCOMPARE(zone(), "grid");
            sample(i, "idle");
        }
        QTest::qWait(30000);
        sample(cycles, "settled");
    }
    void playback() {
        const auto clip = qEnvironmentVariable("TV_TEST_CLIP");
        if (clip.isEmpty()) QSKIP("Set TV_TEST_CLIP to the synthetic 18s Orchard MP4 and use the EGL test platform");
        QVERIFY(QFileInfo(clip).isFile());
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        Backend backend(nullptr, dir.filePath("play.json"), &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QVERIFY(window);
        QVERIFY(backend.parseSearchJson(results(5), "demo"));
        press(Qt::Key_Right);
        QCOMPARE(selected(), 1);
        const auto url = QUrl::fromLocalFile(clip).toString();
        MediaControl control(&backend);
        auto *mpris = control.findChild<MprisPlayerAdaptor *>();
        QVERIFY(mpris);
        QVERIFY(!mpris->canPlay());
        QVERIFY(!mpris->canSeek());
        connect(&control, &MediaControl::playPauseRequested, &backend, &Backend::mprisPlayPause);
        connect(&control, &MediaControl::seekRequested, &backend, &Backend::mprisSeek);
        for (int i = 0; i < 10; ++i) {
            QElapsedTimer clock;
            clock.start();
            backend.playVideo(url, "Studio test", "StreamHub");
            QTRY_VERIFY(backend.playing());
            auto *player = window->findChild<MpvItem *>();
            QVERIFY(player);
            QTRY_VERIFY_WITH_TIMEOUT(player->duration() > 16 && player->position() > 0, 6000);
            qInfo() << "cycle" << i+1 << "progress_ms" << clock.elapsed();
            if (!i) {
                qInfo() << "renderer" << window->rendererInterface()->graphicsApi();
                shot("playing");
                auto frame = window->grabWindow();
                QCOMPARE(frame.size(), window->size());
                // The fixture has six vertical areas of saturated color.
                int colored = 0;
                for (int x = 60; x < 1280; x += 100)
                    if (frame.pixelColor(x, 320).saturation() > 90) ++colored;
                QVERIFY(colored >= 8);
            }
            QVERIFY(mpris->canPause() && mpris->canSeek());
            QVERIFY(mpris->position() > 0);
            QVERIFY(!mpris->canGoNext() && !mpris->canGoPrevious());
            QCOMPARE(backend.playbackControls(), 3u);
            if (i % 2) mpris->Pause();
            else press(Qt::Key_Return);
            QTRY_VERIFY(player->paused());
            QCOMPARE(mpris->playbackStatus(), "Paused");
            QCOMPARE(backend.playbackControls(), 35u);
            if (!i) {
                shot("paused");
                press(Qt::Key_Down);
                auto *options = window->findChild<QObject *>("playbackOptions");
                QVERIFY(options);
                QTRY_VERIFY(options->property("opened").toBool());
                shot("playback-options");
                press(Qt::Key_Down, 2);
                press(Qt::Key_Right);
                press(Qt::Key_Return);
                QTRY_COMPARE(player->speed(), 1.25);
                press(Qt::Key_Left);
                press(Qt::Key_Return);
                QTRY_COMPARE(player->speed(), 1.);
                press(Qt::Key_Escape);
                QTRY_VERIFY(!options->property("visible").toBool());
                QVERIFY(player->paused());
            }
            if (i % 2) mpris->Seek(5000000);
            else press(Qt::Key_Right);
            QTRY_VERIFY_WITH_TIMEOUT(player->position() >= 4, 3000);
            press(Qt::Key_Left);
            QTRY_VERIFY_WITH_TIMEOUT(player->position() < 4, 3000);
            if (i % 2) mpris->Play();
            else press(Qt::Key_Space);
            QTRY_VERIFY(!player->paused());
            press(Qt::Key_Escape);
            QTRY_VERIFY(!backend.playing());
            QTRY_VERIFY(!window->findChild<MpvItem *>());
            QCOMPARE(mpris->playbackStatus(), "Stopped");
            QCOMPARE(backend.playbackControls(), 0u);
            QCOMPARE(selected(), 1);
            QCOMPARE(zone(), "grid");
        }
        backend.playVideo(QUrl::fromLocalFile(dir.filePath("absent.mp4")).toString(), "Unavailable");
        QTRY_VERIFY_WITH_TIMEOUT(!window->property("playerErrorText").toString().isEmpty(), 5000);
        shot("error");
        press(Qt::Key_Right);
        QVERIFY(window->property("secondaryAction").toBool());
        press(Qt::Key_Return);
        QTRY_VERIFY(!backend.playing());
        backend.playVideo(url, "Recovery");
        auto *player = window->findChild<MpvItem *>();
        QVERIFY(player);
        QTRY_VERIFY(player->duration() > 16);
        player->seekAbsolute(17.5);
        QTRY_VERIFY_WITH_TIMEOUT(!backend.playing(), 5000);
        QCOMPARE(selected(), 1);
    }
    void historyFocus() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        QFile file(dir.filePath("resume.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(QJsonDocument(QJsonArray{clips[0], clips[1], clips[2]}).toJson()) > 0);
        file.close();
        Backend backend(nullptr, file.fileName(), &offline);
        backend.setSponsorBlockEnabled(false);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QVERIFY(window);
        QVERIFY(backend.parseSearchJson(results(5), "demo"));
        QTRY_COMPARE(zone(), "grid");
        press(Qt::Key_Up);
        QCOMPARE(zone(), "history");
        press(Qt::Key_Right, 2);
        press(Qt::Key_Return);
        QCOMPARE(backend.currentUrl(), clips[2].toObject()["url"].toString());
        backend.recordProgress(100, 723);
        press(Qt::Key_Escape);
        QTRY_VERIFY(!backend.playing());
        QCOMPARE(zone(), "history");
        QCOMPARE(window->property("historyIndex").toInt(), 0);
        press(Qt::Key_Return);
        QCOMPARE(backend.currentUrl(), clips[2].toObject()["url"].toString());
        QCOMPARE(backend.currentResumePosition(), 100.);
        for (int remaining = 3; remaining > 0; --remaining) {
            if (remaining != 3) press(Qt::Key_Return);
            backend.recordProgress(723, 723);
            press(Qt::Key_Escape);
            QTRY_VERIFY(!backend.playing());
            QCOMPARE(backend.history().size(), 3);
            QCOMPARE(zone(), remaining == 1 ? QString("grid") : QString("history"));
        }
    }
    void shelf() {
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Offline offline;
        QFile file(dir.filePath("shelf.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(QJsonDocument(clips).toJson()) > 0);
        file.close();
        Backend backend(nullptr, file.fileName(), &offline);
        QQmlApplicationEngine engine;
        load(engine, backend, theme, translator);
        QVERIFY(window);
        QVERIFY(backend.parseSearchJson(results(23), "demo"));
        QTRY_COMPARE(zone(), "grid");
        shot("shelf");
        press(Qt::Key_Up);
        QCOMPARE(zone(), "history");
        press(Qt::Key_Right, 11);
        QCOMPARE(window->property("historyIndex").toInt(), 11);
        auto *heading = window->findChild<QObject *>("historyTitle");
        QVERIFY(heading);
        QCOMPARE(heading->property("text").toString(), clips[11].toObject()["title"].toString());
        shot("history");
        press(Qt::Key_Down);
        QCOMPARE(zone(), "grid");
        QVERIFY(heading->property("text").toString().isEmpty());
        press(Qt::Key_Right, 2);
        QCOMPARE(selected(), 2);
        QTRY_VERIFY(visualChild(window->contentItem(), "cardTitle2"));
        auto *title = visualChild(window->contentItem(), "cardTitle2");
        QTRY_COMPARE(title->property("lineCount").toInt(), 2);
        QVERIFY(!title->property("truncated").toBool());
        shot("long-title");
        press(Qt::Key_Left, 2);
        for (int i = 0; i < 20; ++i) {
            press(Qt::Key_Right);
            QCOMPARE(selected(), 1);
            press(Qt::Key_Left);
            QCOMPARE(selected(), 0);
            press(Qt::Key_Escape);
            QCOMPARE(zone(), "rail");
            press(Qt::Key_Up);
            press(Qt::Key_Return);
            auto *search = window->findChild<QObject *>("tvSearch");
            QVERIFY(search);
            QTRY_VERIFY(search->property("opened").toBool());
            press(Qt::Key_Escape);
            QTRY_VERIFY(!search->property("visible").toBool());
            press(Qt::Key_Right);
            QCOMPARE(zone(), "grid");
        }
    }
};
QTEST_MAIN(TvUi)
#include "tv_ui.moc"
