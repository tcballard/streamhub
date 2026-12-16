// No display, network, credentials or installed profiles are used here.
#ifdef TEST_WPE_PLATFORM
#include "../wpe/navigation.h"
#include "../wpe/profile_owner.h"
#include "../wpe/initial_load.h"
#include <memory>
#endif
#include "../wpe/document_start.h"
#include "../wpe/iplayer.h"
#include "../wpe/session.h"
#include "backend.h"
#include <QJSEngine>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QtTest>
#include <csignal>
#include <cstdio>

namespace {

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// A child in place of WPE verifies argv, delivery and shutdown. Its ledger
// contains only a test-case name and PID, even if a launch is malformed.
int stub(const QStringList &args) {
    if (args.size() != 4 || args.last() != "--url-stdin") return 10;
    QFile input;
    if (!input.open(stdin, QIODevice::ReadOnly)) return 11;
    const auto line = input.readLine();
    if (!line.startsWith("https://test.invalid/") || !line.endsWith("?private=fixture\n"))
        return 12;
    const auto mode = line.split('/').last().split('?').first();
    if (mode == "hung") std::signal(SIGTERM, SIG_IGN);
    QFile ledger(args.at(2));
    if (!ledger.open(QIODevice::Append)) return 13;
    ledger.write(mode + " " + QByteArray::number(QCoreApplication::applicationPid()) + "\n");
    ledger.close();
    if (mode == "hold" || mode == "hung") QThread::sleep(15);
    if (mode == "crash") std::raise(SIGKILL);
    return mode == "fail" ? 1 : 0;
}

int browserStub(const QStringList &args) {
    // This executable also stands in for streamhub-wpe in the isolated
    // backend integration test. It never enters WebKit or opens a URL.
    const bool custom = args.mid(1) == QStringList{"--fullscreen", "--url-stdin"};
    const bool dedicated = args.mid(1) == QStringList{"--fullscreen", "--provider", "custom-example", "--activate-stdin"}
        || args.mid(1) == QStringList{"--fullscreen", "--provider", "twitch", "--activate-stdin"};
    if (!custom && !dedicated && args.mid(1) != QStringList{"--fullscreen", "--title", "StreamHub — YouTube", "--url-stdin"})
        return 20;
    QFile input, ledger("browser-pids");
    if (!input.open(stdin, QIODevice::ReadOnly)) return 21;
    if (!dedicated) {
        const auto address = input.readLine();
        if (!custom && address == "https://www.youtube.com/watch?v=abcdefghijk\n") {
            if (!QFile("watch").open(QIODevice::WriteOnly)) return 25;
        } else if (address != (custom ? "https://test.invalid/fixture\n" : "https://www.youtube.com\n")) return 21;
    }
    if (!ledger.open(QIODevice::Append)) return 22;
    if (dedicated && !QFile("dedicated").open(QIODevice::WriteOnly)) return 23;
    ledger.write(QByteArray::number(QCoreApplication::applicationPid()) + "\n");
    ledger.close();
    if (readFile("browser-pids").count('\n') == 2) return 1;
    if (dedicated) {
        QFile activations("activations");
        if (!activations.open(QIODevice::Append)) return 24;
        char byte;
        while (::read(STDIN_FILENO, &byte, 1) == 1) {
            activations.putChar(byte);
            activations.flush();
        }
        return 0;
    }
    QThread::sleep(15);
    return 0;
}

#ifdef TEST_WPE_PLATFORM
// Start several processes together without a display. Exactly one process
// owns the browser data and receives the other launches via the FIFO.
int ownerStub(const QStringList &args) {
    if (args.size() != 4) return 31;
    std::signal(SIGPIPE, SIG_IGN);
    web::ProfileOwner owner;
    const auto profile = args.at(2).toUtf8();
    const auto runtime = args.at(3).toUtf8();
    const auto result = owner.acquire(profile, runtime, web::provider("iplayer"), "", 2500);
    if (result == web::ProfileOwner::Result::Activated) return 0;
    if (result != web::ProfileOwner::Result::Primary) return 32;
    int activations = 0;
    bool interrupted = false;
    owner.onStop = [&] { interrupted = true; };
    owner.onActivate = [&](const std::string &) { ++activations; };
    std::puts("primary");
    std::fflush(stdout);
    const auto deadline = g_get_monotonic_time() + 6000000;
    while (!interrupted && activations < 5 && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(nullptr, false);
        g_usleep(5000);
    }
    return interrupted || activations != 5 ? 33 : 0;
}
#endif

struct Fixture {
    QTemporaryDir dir;
    QString log = dir.filePath("children");
    QList<bool> failures;
    WpeSession session;

    void launch(QByteArray name) {
        session.open(QCoreApplication::applicationFilePath(), {"--stub", log},
            "https://test.invalid/" + name + "?private=fixture",
            [this](bool error) { failures.append(error); });
    }
    QString pidPath() const {
        return "/proc/" + QString::fromLatin1(readFile(log).trimmed().split(' ').last());
    }
};

} // namespace

class WebTests : public QObject {
    Q_OBJECT
private slots:
    void repeatedLaunch() {
        Fixture f;
        QVERIFY(f.dir.isValid());
        for (int i = 1; i <= 10; ++i) {
            f.launch("ok");
            QTRY_COMPARE(f.failures.size(), i);
            QVERIFY(!f.failures.last());
            QVERIFY(!QFileInfo::exists(f.pidPath()));
        }
        QCOMPARE(readFile(f.log).count('\n'), 10);
    }

    void duplicatesAndSwitching() {
        Fixture f;
        f.launch("hold");
        f.launch("hold");
        QTRY_VERIFY(readFile(f.log).startsWith("hold "));
        const auto old = f.pidPath();
        QVERIFY(QFileInfo::exists(old));
        f.launch("hold");
        f.launch("stale");
        f.launch("ok");
        QTRY_COMPARE(f.failures.size(), 1);
        QVERIFY(!f.failures.first());
        QVERIFY(!QFileInfo::exists(old));
        QCOMPARE(readFile(f.log).count('\n'), 2);
        QVERIFY(readFile(f.log).contains("\nok "));
    }

    void missingCrashedAndReopened() {
        Fixture f;
        f.session.open(f.dir.filePath("absent"), {}, "unused",
                       [&f](bool error) { f.failures.append(error); });
        QTRY_COMPARE(f.failures.size(), 1);
        f.launch("fail");
        QTRY_COMPARE(f.failures.size(), 2);
        f.launch("crash");
        QTRY_COMPARE(f.failures.size(), 3);
        f.launch("ok");
        QTRY_COMPARE(f.failures.size(), 4);
        QCOMPARE(f.failures, QList<bool>({true, true, true, false}));
    }

    void closeCancelsPendingAndReapsUnresponsiveChild() {
        Fixture f;
        f.launch("hung");
        QTRY_VERIFY(readFile(f.log).startsWith("hung "));
        const auto pid = f.pidPath();
        QVERIFY(QFileInfo::exists(pid));
        f.launch("stale");
        f.session.close();
        QTRY_COMPARE_WITH_TIMEOUT(f.failures.size(), 1, 5000);
        QVERIFY(!f.failures.first());
        QVERIFY(!QFileInfo::exists(pid));
        QCOMPARE(readFile(f.log).count('\n'), 1);
    }

    void parentExit() {
        QString pid;
        {
            Fixture f;
            f.launch("hold");
            QTRY_VERIFY(readFile(f.log).startsWith("hold "));
            pid = f.pidPath();
            QVERIFY(QFileInfo::exists(pid));
        }
        QVERIFY(!QFileInfo::exists(pid));
    }

    void backendLifecycle() {
        const auto self = QCoreApplication::applicationFilePath();
        if (QFileInfo(self).fileName() != "isolated-test") {
            QTemporaryDir dir;
            QVERIFY(dir.isValid());
            const auto copy = dir.filePath("isolated-test");
            QVERIFY(QFile::copy(self, copy));
            QVERIFY(QFile::link(copy, dir.filePath("streamhub-wpe")));
            QProcess test;
            test.setWorkingDirectory(dir.path());
            test.setProcessChannelMode(QProcess::MergedChannels);
            test.start(copy, {"backendLifecycle"});
            QVERIFY(test.waitForFinished(12000));
            QVERIFY2(test.exitCode() == 0 && test.exitStatus() == QProcess::NormalExit,
                     test.readAll().constData());
            return;
        }
        // Fail closed if the test stand-in is missing.
        QCOMPARE(QFileInfo(QCoreApplication::applicationDirPath() + "/streamhub-wpe").canonicalFilePath(), self);
        struct Offline : QNetworkAccessManager {
            QNetworkReply *createRequest(Operation, const QNetworkRequest &, QIODevice *) override {
                return QNetworkAccessManager::createRequest(GetOperation, QNetworkRequest(QUrl("data:,fixture")));
            }
        } offline;
        Backend backend(nullptr, QDir::current().filePath("history.json"), &offline);
        backend.setTvMode(true);
        QSignalSpy notices(&backend, &Backend::webNotice);
        auto launched = [] { return readFile("browser-pids").count('\n'); };
        auto lastPid = [] {
            return "/proc/" + QString::fromLatin1(readFile("browser-pids").trimmed().split('\n').last());
        };
        backend.launchYouTubeWeb();
        backend.launchYouTubeWeb();
        QTRY_COMPARE(launched(), 1);
        QVERIFY(QFileInfo::exists(lastPid()));
        backend.playVideo("file:///fixture.mp4", "Clip");
        QVERIFY(backend.playing());
        QTRY_VERIFY(!QFileInfo::exists(lastPid()));
        backend.launchYouTubeWeb();
        QVERIFY(!backend.playing());
        QTRY_COMPARE(launched(), 2);
        QTRY_VERIFY(notices.last().first().toString().contains("stopped"));
        backend.launchYouTubeWeb();
        QTRY_COMPARE(launched(), 3);
        const auto old = lastPid();
        backend.windowActivated();
        QVERIFY(QFileInfo::exists(old));
        backend.launchYouTubeWeb();
        backend.launchYouTubeWeb();
        QTRY_COMPARE(launched(), 4);
        QVERIFY(!QFileInfo::exists(old));
        backend.closeWebService();
        QTRY_VERIFY(!QFileInfo::exists(lastPid()));
        QTRY_VERIFY(notices.last().first().toString().isEmpty());
        QVERIFY(backend.addCustomService("Example", "https://test.invalid/fixture"));
        backend.openService("custom-example");
        QTRY_COMPARE(launched(), 5);
        QVERIFY(QFileInfo::exists("dedicated"));
        const auto page = lastPid();
        backend.viewRaised();
        QVERIFY(QFileInfo::exists(page));
        backend.windowActivated();
        backend.openService("custom-example");
        backend.openService("custom-example");
        QTRY_COMPARE(readFile("activations"), "A");
        backend.windowActivated();
        backend.openService("custom-example");
        QTRY_COMPARE(readFile("activations"), "AA");
        QCOMPARE(launched(), 5);
        QCOMPARE(lastPid(), page);
        backend.toggleService("custom-example");
        QTRY_VERIFY(!QFileInfo::exists(lastPid()));
        const auto rejectStale = [&] {
            notices.clear();
            backend.openService("custom-example");
            QCOMPARE(notices.size(), 1);
            QVERIFY(notices.last().first().toString().contains("Apps & accounts"));
            QVERIFY(backend.activeWebUrl().isEmpty());
            QCOMPARE(launched(), 5);
        };
        rejectStale();
        Backend editor(nullptr, QDir::current().filePath("history.json"));
        QVERIFY(editor.setProviderApp("custom-example", true));
        backend.refreshProviderApps();
        QVERIFY(editor.setProviderApp("custom-example", false));
        rejectStale();
        editor.removeCustomService("custom-example");
        rejectStale();
        QVERIFY(editor.addCustomService("Example", "https://test.invalid/fixture"));
        backend.refreshProviderApps();
        editor.removeCustomService("custom-example");
        QVERIFY(editor.addCustomService("Example", "https://test.invalid/replacement"));
        rejectStale();
        // The user reviews the replacement. Its next launch must use
        // a fresh browser even though it has the same ID as the old one.
        backend.openService("custom-example");
        QTRY_COMPARE(launched(), 6);
        const auto replacement = lastPid();
        editor.removeCustomService("custom-example");
        QVERIFY(editor.addCustomService("Example", "https://test.invalid/fixture"));
        backend.refreshProviderApps();
        backend.windowActivated();
        backend.openService("custom-example");
        QTRY_COMPARE(launched(), 7);
        QVERIFY(!QFileInfo::exists(replacement));
        backend.closeWebService();
        QTRY_VERIFY(!QFileInfo::exists(lastPid()));

        // A package can supply a launcher independently of sidebar choices.
        QFile packaged("launcher-data/applications/org.omarchy.streamhub-twitch.desktop");
        QVERIFY(packaged.open(QIODevice::WriteOnly));
        packaged.write("[Desktop Entry]\nType=Application\nName=Twitch\nExec=streamhub-open --provider twitch\n");
        packaged.close();
        QVERIFY(!backend.allServices().at(7).toMap().value("enabled").toBool());
        backend.openService("twitch");
        QTRY_COMPARE(launched(), 8);
        QVERIFY(backend.activeWebUrl().isEmpty());
        backend.closeWebService();
        QTRY_VERIFY(!QFileInfo::exists(lastPid()));

        backend.playVideo("https://www.youtube.com/watch?v=abcdefghijk&x=private-check", "Clip");
        QVERIFY(!backend.watchInBrowser());
        QVERIFY(!QFileInfo::exists("watch"));
        backend.openWatchPage();
        QVERIFY(!backend.playing());
        QTRY_COMPARE(launched(), 9);
        QVERIFY(QFileInfo::exists("watch"));
        backend.closeWebService();
        QTRY_VERIFY(!QFileInfo::exists(lastPid()));
        QVERIFY(QFile::remove("streamhub-wpe"));
        QVERIFY(!backend.hasWebPlayer());
        backend.playVideo("abcdefghijk", "Clip");
        backend.openWatchPage();
        QVERIFY(backend.playing());
        QCOMPARE(launched(), 9);
        backend.stopPlayback();
    }

    void documentStart() {
        QJSEngine js;
        auto eval = [&](const QString &code) {
            const auto result = js.evaluate(code);
            if (result.isError()) QTest::qFail(qPrintable(result.toString()), __FILE__, __LINE__);
            return result;
        };
        eval(R"JS(
            var location = {hostname:"www.bbc.co.uk", pathname:"/iplayer"};
            var window = {}, handlers = {};
            var style = null, count = 0, fullscreen = 0;
            var document = {
                head:null, documentElement:null, getElementById:() => style,
                createElement:() => ({}), addEventListener:(name, f) => handlers[name] = f
            };
            var video = {tagName:"VIDEO", videoWidth:640, muted:true, closest:() => null,
                           requestFullscreen:() => { fullscreen++ }};
        )JS");
        eval(QString::fromUtf8(web::kTvPlayback));
        QVERIFY(!eval("handlers.DOMContentLoaded").toBool());
        eval(QString::fromUtf8(web::kInitScript));
        eval("document.head = { appendChild: s => { style = s; count++ } }; handlers.DOMContentLoaded()");
        QVERIFY(eval("style.textContent.includes('scrollbar-width')").toBool());
        QVERIFY(!eval("style.textContent.includes('#orb-banner')").toBool());
        eval("handlers.DOMContentLoaded(); handlers.play({target:video})");
        QCOMPARE(eval("count").toInt(), 1);
        QCOMPARE(eval("fullscreen").toInt(), 0);
        eval("video.muted = false; handlers.play({target:video})");
        QCOMPARE(eval("fullscreen").toInt(), 1);
        for (const auto host : {"www.youtube.com", "youtube.com", "m.youtube.com"}) {
            eval(QString("location.hostname = '%1'; handlers.play({target:video})").arg(host));
            QCOMPARE(eval("fullscreen").toInt(), 1);
        }
        eval("location.hostname = 'unrelatedyoutube.com'; handlers.play({target:video})");
        QCOMPARE(eval("fullscreen").toInt(), 2);
    }

    void iPlayerLayout() {
        const auto *script = web::iPlayerLayout("iplayer", false);
        QVERIFY(script != nullptr);
        QCOMPARE(web::iPlayerLayout(nullptr, false), script);
        QVERIFY(!web::iPlayerLayout(nullptr, true));
        QVERIFY(!web::iPlayerLayout("iplayer", true));
        for (const auto *id : {"youtube", "itvx", "custom-iplayer"})
            QVERIFY(!web::iPlayerLayout(id, false));

        QJSEngine js;
        auto eval = [&](const QString &code) {
            const auto result = js.evaluate(code);
            if (result.isError()) QTest::qFail(qPrintable(result.toString()), __FILE__, __LINE__);
            return result;
        };
        eval(R"JS(
            var location = { protocol: "https:", hostname: "www.bbc.co.uk", pathname: "/iplayer" };
            var style = null, count = 0, observer = null;
            var root = { appendChild: s => { style = s; count++ } };
            var document = { head: null, documentElement: null,
                getElementById: id => style && style.id === id ? style : null,
                createElement: tag => ({tag}) };
            function MutationObserver(fn) {
                this.observe = () => { observer = fn };
                this.disconnect = () => { observer = null };
            }
        )JS");
        // Document creation can precede <html>. Stop observing after the
        // first insertion, even when BBC hydrates or replaces the menu.
        const auto layout = QString::fromUtf8(script);
        eval(layout);
        QVERIFY(eval("observer && !style").toBool());
        eval("document.documentElement = root; observer()");
        QVERIFY(eval("!observer && style.tag === 'style'").toBool());
        QVERIFY(eval("style.textContent.includes('.orbit-header-links')").toBool());
        QVERIFY(eval("style.textContent.includes('#orb-footer')").toBool());
        eval(layout);
        QCOMPARE(eval("count").toInt(), 1);
        eval("style = null; document.head = root; location.pathname = '/iplayer/search'");
        eval(layout);
        QCOMPARE(eval("count").toInt(), 2);
        eval("style = null; location.pathname = '/iplayer-other'");
        eval(layout);
        eval("location.pathname = '/account'");
        eval(layout);
        eval("location.pathname = '/iplayer'; location.hostname = 'unrelatedbbc.co.uk'");
        eval(layout);
        eval("location.hostname = 'www.bbc.co.uk'; location.protocol = 'http:'");
        eval(layout);
        QCOMPARE(eval("count").toInt(), 2);
    }

    void tvMediaKeys() {
        QJSEngine js;
        auto eval = [&](const QString &code) {
            const auto result = js.evaluate(code);
            if (result.isError()) QTest::qFail(qPrintable(result.toString()), __FILE__, __LINE__);
            return result;
        };
        eval(R"JS(
            var handlers = {}, calls = [], timers = [];
            var window = {addEventListener: (type, fn, capture) => {
                if (type === 'keydown') handlers[capture ? 'capture' : 'bubble'] = fn;
            }};
            var setTimeout = fn => timers.push(fn);
            var media = {isConnected:true, currentSrc:'clip', played:[1], paused:false,
                pause() { this.paused = true; calls.push('pause'); },
                play() { this.paused = false; calls.push('play'); }};
            var players = [media];
            var document = {querySelectorAll:() => players};
            function press(key, change = {}, site = () => {}) {
                const e = Object.assign({isTrusted:true, key}, change);
                handlers.capture(e);
                if (!e.stopped) handlers.bubble(e);
                site(e);
                while (timers.length) timers.shift()();
                return calls.join(',');
            }
        )JS");
        eval(QString::fromUtf8(web::kTvMediaKeys));
        QCOMPARE(eval("press('MediaPlay')").toString(), "");
        QCOMPARE(eval("press('MediaPause'); press('MediaPause')").toString(), "pause");
        QCOMPARE(eval("press('MediaPlay'); press('MediaPlay')").toString(), "pause,play");
        QCOMPARE(eval("press('MediaPlayPause'); press('MediaPlayPause',{repeat:true})").toString(), "pause,play,pause");
        QCOMPARE(eval("press('MediaPlay',{code:'MediaPlayPause'})").toString(), "pause,play,pause,play");
        QCOMPARE(eval("press('MediaPlay',{code:'MediaPlayPause'})").toString(), "pause,play,pause,play,pause");
        // Keep the provider's own handling and avoid an accidental second
        // toggle, including when a listener runs later on the same target.
        QCOMPARE(eval(R"JS(
            calls.length = 0;
            press('MediaPlayPause', {}, () => media.play());
            press('MediaPause', {}, e => e.defaultPrevented = true);
            press('MediaPause', {stopped:true});
            press('MediaPause', {isTrusted:false});
            press('MediaPause', {isComposing:true});
            press('Space');
            press('MediaPause', {}, () => media.currentSrc = 'new');
            press('MediaPause', {}, () => media.isConnected = false);
        )JS").toString(), "play");
        QCOMPARE(eval(R"JS(
            media.isConnected = true;
            calls.length = 0;
            players.push({paused:false});
            press('MediaPause');
            players.pop();
            media.ended = true;
            press('MediaPause');
            media.ended = false;
            media.paused = true;
            media.played = [];
            press('MediaPlay');
        )JS").toString(), "");
    }

    void offscreenConsentFocus() {
        QJSEngine js;
        auto eval = [&](const QString &code) {
            const auto result = js.evaluate(code);
            if (result.isError()) QTest::qFail(qPrintable(result.toString()), __FILE__, __LINE__);
            return result;
        };
        eval(R"JS(
            var location = {hostname:'www.youtube.com'}, innerWidth=1280, innerHeight=720;
            var handlers={}, scrolls=0, background=0, dir='ltr', visible=true;
            var window = {addEventListener:(name, fn, capture)=>{ if (capture) handlers[name]=fn }};
            var getComputedStyle=()=>({direction:dir});
            var button=(left,top,link=false)=>({
                tabIndex:0, closest:()=>null, matches:s=>s.includes(link?'a[href]':'button'),
                setAttribute(){ this.ring=true }, removeAttribute(){ this.ring=false },
                getBoundingClientRect:()=>({left,top,width:100,height:40}),
                focus(){ document.activeElement=this }, scrollIntoView:()=>scrolls++
            });
            var buttons=[button(744,24),button(705,746),button(595,746),button(819,746,true),button(338,814,true)];
            var container={matches:()=>false}, field={matches:()=>true};
            var dialog={matches:()=>true, querySelector:q=>q.startsWith('a['),
                        querySelectorAll:s=>buttons.filter(b=>b.matches(s)), contains:()=>true};
            var document={activeElement:container, addEventListener:()=>{},
                          querySelector:()=>buttons.find(item=>item.ring),
                          elementFromPoint:()=>({closest:()=>visible ? dialog : null})};
            function press(key, type='keydown') {
                let stopped=false;
                handlers[type]({isTrusted:true,key,type,preventDefault:()=>{},stopImmediatePropagation:()=>stopped=true});
                if (!stopped) ++background;
                return buttons.indexOf(document.activeElement);
            }
        )JS");
        eval(QString::fromUtf8(web::kTvVisibleFocus));
        QCOMPARE(eval("press('ArrowDown')").toInt(), 2);
        QCOMPARE(eval("press('ArrowRight')").toInt(), 1);
        QVERIFY(eval("buttons.filter(b=>b.ring).length===1 && buttons[1].ring").toBool());
        QCOMPARE(eval("press('ArrowDown')").toInt(), 1);
        QVERIFY(eval("buttons[1].ring").toBool());
        QCOMPARE(eval("press('ArrowRight','keyup')").toInt(), 1);
        QCOMPARE(eval("press('ArrowRight'); press('ArrowRight')").toInt(), 3);
        QCOMPARE(eval("press('ArrowLeft')").toInt(), 1);
        QCOMPARE(eval("scrolls").toInt(), 5);
        QCOMPARE(eval("document.activeElement=container; dir='rtl'; press('ArrowUp')").toInt(), 3);
        QCOMPARE(eval("background").toInt(), 0);
        QCOMPARE(eval("press('Enter'); document.activeElement=field; press('ArrowDown')").toInt(), -1);
        QCOMPARE(eval("document.activeElement=container; visible=false; press('ArrowDown')").toInt(), -1);
        QCOMPARE(eval("background").toInt(), 3);
        eval("handlers={}; location.hostname='unrelatedyoutube.com'");
        eval(QString::fromUtf8(web::kTvVisibleFocus));
        QVERIFY(eval("!handlers.keydown").toBool());
    }

    void customServices() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto history = dir.filePath("history.json");
        const auto services = dir.filePath("services.json");
        Backend backend(nullptr, history);
        for (const auto *url : {"", "not a host", "https://", "javascript:alert(1)", "file:///tmp/test",
                                "https://fixture:demo@test.invalid", "user@test.invalid", "http://host:99999",
                                "http://127.0.0.1:0", "http://local.test/?api_key=fixture",
                                "https://test.invalid/#access_token=demo", "https://host/?X-Plex-Token=demo",
                                "https://test.invalid/#/web?access_token=demo", "https://host/#/web?X-Plex-Token=demo",
                                "https://test.invalid/#/route?%61pi_key=demo", "https://host/#?password=demo"})
            QVERIFY(!backend.addCustomService("Example", url));
        QVERIFY(!QFileInfo::exists(services));
        backend.setCookieBrowser("");
        const auto saved = QJsonDocument::fromJson(readFile(services)).object();
        QVERIFY(saved.contains("youtube_cookies"));
        QCOMPARE(saved.value("youtube_cookies").toString(), QString());
        for (const auto *url : {"example.invalid", "localhost:8096/web", "http://192.168.2.3:8096",
                                "http://[::1]:8096", "HTTPS://example.invalid/videos?q=one%20two#/web?plain=test"})
            QVERIFY(backend.addCustomService("Example", url));
        QCOMPARE(backend.allServices().size(), 17);
        QCOMPARE(Backend(nullptr, history).allServices().size(), 17);
        QVERIFY(!(QFileInfo(services).permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther)));

        backend.setSponsorBlockEnabled(true); // Toggle off below to exercise the failed write.
        QVERIFY(backend.sponsorBlockEnabled());
        QFile damaged(services);
        QVERIFY(damaged.open(QIODevice::WriteOnly | QIODevice::Truncate));
        damaged.write("incomplete");
        damaged.close();
        QSignalSpy notices(&backend, &Backend::webNotice);
        backend.setSponsorBlockEnabled(false);
        QCOMPARE(notices.size(), 1);
        QVERIFY(!backend.sponsorBlockEnabled());
        QVERIFY(!backend.addCustomService("Another", "valid.invalid"));
        backend.toggleService("netflix");
        backend.removeCustomService("custom-example");
        QCOMPARE(backend.allServices().size(), 17);
        QCOMPARE(backend.services().size(), 11);
        QCOMPARE(readFile(services), "incomplete");
    }

#ifdef TEST_WPE_PLATFORM
    void standaloneMetadata() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto app = QCoreApplication::applicationDirPath() + "/streamhub-wpe";
        QProcess child;
        child.setWorkingDirectory(dir.path());
        QProcessEnvironment env;
        env.insert("HOME", dir.path());
        env.insert("XDG_DATA_HOME", dir.path());
        env.insert("XDG_RUNTIME_DIR", dir.path());
        child.setProcessEnvironment(env);
        child.start(app, {"--list-providers"});
        QVERIFY(child.waitForFinished(4000));
        QCOMPARE(child.exitCode(), 0);
        QCOMPARE(child.readAllStandardError(), QByteArray());
        const auto output = child.readAllStandardOutput();
        QCOMPARE(output.count('\n'), 11);
        QVERIFY(!output.contains("youtube"));
        QVERIFY(!output.contains("://"));
        QVERIFY(!QDir(dir.filePath("streamhub")).exists());
        for (const auto &site : web::sites) {
            if (!site.standalone) continue;
            QCOMPARE(web::provider(site.id), &site);
            QVERIFY(g_application_id_is_valid(site.appId().c_str()));
            QCOMPARE(site.appId(), std::string("org.omarchy.streamhub-") + site.id);
            QCOMPARE(output.count(QByteArray(site.id) + '\t' + site.appId().c_str() + '\t' + site.name + '\n'), 1);
        }
        QCOMPARE(web::provider("iplayer")->name, "BBC iPlayer");
        QVERIFY(!web::provider("youtube"));
        QVERIFY(!web::provider("iplayer/other"));
        QVERIFY(!web::provider("custom"));
    }

    void duplicateProvider() {
        // The real CLI exits via the existing profile owner, before opening a
        // display, initializing WebKit, or following any provider requests.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto path = dir.filePath("streamhub/wpe/data").toUtf8();
        auto runtime = dir.path().toUtf8();
        const auto app = QCoreApplication::applicationDirPath() + "/streamhub-wpe";
        QProcessEnvironment env;
        env.insert("HOME", dir.path());
        env.insert("XDG_DATA_HOME", dir.path());
        env.insert("XDG_RUNTIME_DIR", dir.path());
        env.insert("WAYLAND_DISPLAY", "missing-test-display");
        env.insert("WPE_DISPLAY", "not-a-display");
        env.insert("XDG_ACTIVATION_TOKEN", "local-fixture");
        for (const auto &site : web::sites) {
            if (!site.standalone) continue;
            web::ProfileOwner owner;
            bool stop = false;
            QStringList tokens;
            owner.onStop = [&] { stop = true; };
            owner.onActivate = [&](const std::string &value) { tokens.append(QString::fromStdString(value)); };
            QCOMPARE(owner.acquire(path, runtime, &site, ""), web::ProfileOwner::Result::Primary);
            QProcess child;
            child.setWorkingDirectory(dir.path());
            child.setProcessEnvironment(env);
            child.start(app, {"--provider", site.id, "--fullscreen"});
            QVERIFY(child.waitForFinished(3000));
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QCOMPARE(child.exitCode(), 0);
            QCOMPARE(child.readAllStandardOutput(), QByteArray());
            QCOMPARE(child.readAllStandardError(), QByteArray());
            g_main_context_iteration(nullptr, false);
            QTRY_COMPARE(tokens, QStringList({"local-fixture"}));
            QVERIFY(!stop);
            QVERIFY(QDir(QString::fromUtf8(path)).isEmpty());
        }
    }

    void customIds() {
        for (const auto *id : {"custom-a", "custom-123", "custom-movie-server", "custom-movieserver-2"})
            QVERIFY(web::customId(id));
        QVERIFY(web::customId("custom-" + std::string(41, 'a')));
        QVERIFY(!web::customId("custom-" + std::string(42, 'a')));
        for (const auto *id : {"", "custom", "custom-", "custom-0-", "custom--a", "custom-a--b", "custom-Hi",
                               "custom-foo.bar", "custom-../release", "custom-name\n", "custom-a_b", "custom-ñ",
                               "youtube", "iplayer", "--custom-a"})
            QVERIFY(!web::customId(id));
        QVERIFY(!web::customId(std::string_view("custom-a\0b", 10)));
        const web::Site entry{"custom-movie-server", "https://fixture.invalid", "Fixture"};
        QCOMPARE(entry.appId(), std::string("org.omarchy.streamhub-custom-movie-server"));
        QVERIFY(g_application_id_is_valid(entry.appId().c_str()));
        QVERIFY(!web::provider(entry.id) && !web::probeUrl(entry.id));
    }

    void launcherDispatch() {
        // Substitute both siblings with this test program. Verify the
        // launcher never expands a custom ID to a name or address in argv.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto app = dir.filePath("streamhub-open");
        QVERIFY(QFile::copy(QCoreApplication::applicationDirPath() + "/streamhub-open", app));
        for (const auto *name : {"streamhub-wpe", "streamhub-youtube", "streamhub"})
            QVERIFY(QFile::link(QCoreApplication::applicationFilePath(), dir.filePath(name)));
        QProcessEnvironment env;
        env.insert("HOME", dir.path());
        env.insert("XDG_RUNTIME_DIR", dir.path());
        env.insert("QT_QPA_PLATFORM", "offscreen");
        env.insert("STREAMHUB_TEST_DISPATCH", "1");
        auto launch = [&](const QStringList &args, int code) {
            QProcess child;
            child.setProcessEnvironment(env);
            child.setWorkingDirectory(dir.path());
            child.start(app, args);
            QVERIFY(child.waitForFinished(3000));
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QCOMPARE(child.exitCode(), code);
            QVERIFY(child.readAllStandardOutput().isEmpty());
            QVERIFY(!child.readAllStandardError().contains("private-fixture"));
        };
        launch({"--hub"}, 0);
        launch({"--hub", "private-fixture"}, 2);
        launch({"--youtube"}, 0);
        launch({"--provider", "iplayer"}, 0);
        launch({"--provider", "custom-example-2"}, 0);
        launch({"--provider", "youtube"}, 2);
        launch({"--provider", "custom--a"}, 2);
        launch({"--provider", "custom-../private-fixture"}, 2);
        launch({"--provider", "custom-example-2", "https://private-fixture.invalid"}, 2);
        QVERIFY(!QDir(dir.filePath(".config")).exists());
    }

    void customProvider() {
        // An existing owner catches the real launcher and WPE before they
        // touch a display, browser or network. Never inherit a live profile.
        using Owner = web::ProfileOwner;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto runtime = dir.path().toUtf8();
        const auto profile = dir.filePath("streamhub/wpe/data").toUtf8();
        const auto folder = dir.filePath("config/stream");
        const auto settings = folder + "/services.json";
        QVERIFY(QDir().mkpath(folder));
        QProcessEnvironment env;
        env.insert("HOME", dir.path());
        env.insert("XDG_CONFIG_HOME", dir.filePath("config"));
        env.insert("XDG_DATA_HOME", dir.path());
        env.insert("XDG_RUNTIME_DIR", dir.path());
        env.insert("XDG_ACTIVATION_TOKEN", "fixture-activation");
        env.insert("WAYLAND_DISPLAY", "missing-test-display");
        env.insert("WPE_DISPLAY", "not-a-display");
        const web::Site site{"custom-example-2", "https://private-fixture.invalid", "Fixture"};
        QStringList tokens;
        bool stopped = false;
        std::unique_ptr<Owner> active;
        const auto own = [&](const char *endpoint) {
            active = std::make_unique<Owner>();
            active->onActivate = [&](const std::string &value) { tokens << QString::fromStdString(value); };
            active->onStop = [&] { stopped = true; };
            const web::Site current{site.id, endpoint, site.name};
            QCOMPARE(active->acquire(profile, runtime, &current, ""), Owner::Result::Primary);
        };
        own(site.url);
        // A lightweight activation must not bypass the saved enabled flag.
        QVERIFY(!Owner::activateExisting(profile, runtime, &site, ""));
        const auto run = [&](bool launcher, bool valid) {
            const auto binary = launcher ? "/streamhub-open" : "/streamhub-wpe";
            QProcess child;
            child.setWorkingDirectory(dir.path());
            child.setProcessEnvironment(env);
            child.start(QCoreApplication::applicationDirPath() + binary, {"--provider", site.id});
            QVERIFY(child.waitForFinished(4000));
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QCOMPARE(child.exitCode(), valid ? 0 : 2);
            QVERIFY(child.readAllStandardOutput().isEmpty());
            const auto errors = child.readAllStandardError();
            QVERIFY(!errors.contains("private-fixture") && !errors.contains("://")
                    && !errors.contains(site.id) && (!valid || errors.isEmpty()));
            g_main_context_iteration(nullptr, false);
            if (valid) QCOMPARE(tokens, QStringList{"fixture-activation"});
            else QVERIFY(tokens.isEmpty());
            tokens.clear();
            QVERIFY(!stopped);
        };
        auto save = [&](const QByteArray &entries) {
            QSaveFile file(settings);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));
            const QByteArray raw = "{\"custom\":[" + entries + "],\"enabled\":{\"youtube\":true}}\n";
            QCOMPARE(file.write(raw), raw.size());
            QVERIFY(file.commit());
        };
        const QByteArray entry = "{\"id\":\"custom-example-2\",\"name\":\"Café : \\\"private-fixture\\\"\","
                                 "\"url\":\"https://private-fixture.invalid\",\"enabled\":true}";
        run(true, false);
        save(entry);
        run(false, true);
        run(true, true);
        // The matching shortcut should only need the launcher. There
        // is deliberately no adjacent player to fall back to here.
        const auto shortcut = dir.filePath("streamhub-open");
        QVERIFY(QFile::copy(QCoreApplication::applicationDirPath() + "/streamhub-open", shortcut));
        auto raise = [&](bool activated) {
            QProcess child;
            child.setProcessEnvironment(env);
            child.setWorkingDirectory(dir.path());
            child.start(shortcut, {"--provider", site.id});
            QVERIFY(child.waitForFinished(4000));
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QCOMPARE(child.exitCode() == 0, activated);
            QVERIFY(child.readAllStandardOutput().isEmpty());
            QVERIFY(!child.readAllStandardError().contains("private-fixture"));
            g_main_context_iteration(nullptr, false);
            if (activated) QCOMPARE(tokens, QStringList{"fixture-activation"});
            else QVERIFY(tokens.isEmpty());
            tokens.clear();
            QVERIFY(!stopped);
        };
        raise(true);
        save(QByteArray(entry).replace("true", "false"));
        raise(false);
        save(QByteArray(entry).replace(site.url, "https://other.invalid"));
        raise(false);
        save(entry);
        for (const auto *endpoint : {"http://localhost:8096", "http://192.168.0.1:80/web",
                                     "http://[::1]:8096/", "https://example.invalid/a?q=one%20two#/web?plain=true"}) {
            own(endpoint);
            save(QByteArray(entry).replace(site.url, endpoint));
            run(true, true);
        }
        own(site.url);
        for (const auto *endpoint : {"file:///tmp/fixture", "javascript:alert(1)", "https:///no-host", "http:// :1234",
                                     "http://host:65536", "http://host:0/", "http://host:/", "http://a..b",
                                     "http://127.0.0.256:8080", "https://host/%00", "https://host/%1f",
                                     "https://user:pass@test.invalid", "https://@host", "https://user%40host",
                                     "https://host\\path", "https://host/%ZZ", "https://host/%0a",
                                     "https://host/?api_key=test", "https://host/#/route?%61ccess_token=test",
                                     "https://host/#X-Plex-Token=test"}) {
            save(QByteArray(entry).replace(site.url, endpoint));
            run(true, false);
        }
        auto disabled = QByteArray(entry).replace("true", "false");
        for (const auto &bad : QList<QByteArray>{
                 disabled, entry + "," + disabled, disabled + "," + entry,
                 QByteArray(entry).replace("true", "1"), QByteArray(entry).replace("true", "\"true\""),
                 QByteArray(entry).replace("true", "false,\"enabled\":true"),
                 QByteArray(entry).replace(site.id, "custom-other"),
                 QByteArray(entry).replace("Café", "\\u0000"), QByteArray(entry).replace("Café", " "),
                 QByteArray(entry).replace("Café", QByteArray(97, 'a')), QByteArray("broken")}) {
            save(bad);
            run(true, false);
        }
        save(entry);
        QVERIFY(!chmod(settings.toUtf8(), 0644));
        run(true, false);
        QVERIFY(!chmod(settings.toUtf8(), 0600));
        const auto other = folder + "/other.json";
        QVERIFY(!link(settings.toUtf8(), other.toUtf8()));
        run(false, false);
        QVERIFY(QFile::remove(settings));
        QVERIFY(QFile::link(other, settings));
        run(true, false);
        QVERIFY(QFile::remove(settings));
        QVERIFY(!mkfifo(settings.toUtf8(), 0600));
        run(false, false);
        QVERIFY(QFile::remove(settings));
        save(entry);
        QVERIFY(!chmod(folder.toUtf8(), 0770));
        run(true, false);
        QVERIFY(!chmod(folder.toUtf8(), 0700));
        run(true, true);
        QVERIFY(QDir(QString::fromUtf8(profile)).isEmpty());
    }

    void customEndpointHandoff() {
        using Owner = web::ProfileOwner;
        using Result = Owner::Result;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto profile = dir.filePath("profile").toUtf8();
        const auto runtime = dir.filePath("run").toUtf8();
        const web::Site original{"custom-media", "https://fixture.invalid/library?source=first", "Library"};
        const web::Site changed{original.id, "https://fixture.invalid/library?source=second", original.name};
        const web::Site missing{original.id, nullptr, original.name};
        Owner malformed;
        QCOMPARE(malformed.acquire(profile, runtime, &missing, ""), Result::Error);
        int activated = 0, released = 0;
        {
            Owner active;
            active.onActivate = [&](const std::string &) { ++activated; };
            active.onStop = [&] { ++released; };
            QCOMPARE(active.acquire(profile, runtime, &original, ""), Result::Primary);
            const auto paths = QDir(QString::fromUtf8(runtime)).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
            QCOMPARE(paths.size(), 1);
            const QDir channels(QString::fromUtf8(runtime) + "/" + paths.first());
            const auto pipes = channels.entryList({"activate-*"}, QDir::System);
            QCOMPARE(pipes.size(), 1);
            QVERIFY(QRegularExpression("^activate-custom-media-[0-9a-f]{64}$").match(pipes.first()).hasMatch());

            // A replacement without a working display cannot raise or stop
            // the previous owner. The unchanged app can still reactivate it.
            Owner unavailable, duplicate;
            unavailable.beforeHandoff = [] { return false; };
            QCOMPARE(unavailable.acquire(profile, runtime, &changed, ""), Result::NotReady);
            QCOMPARE(duplicate.acquire(profile, runtime, &original, ""), Result::Activated);
            g_main_context_iteration(nullptr, false);
            QTRY_COMPARE(activated, 1);
            QCOMPARE(released, 0);

            // The fixture holds the lock until the end of this scope. Do
            // one non-blocking handoff attempt and observe its release signal.
            Owner replacement;
            QCOMPARE(replacement.acquire(profile, runtime, &changed, "", 0), Result::Busy);
            g_main_context_iteration(nullptr, false);
            QTRY_COMPARE(released, 1);
            QCOMPARE(activated, 1);
        }
        Owner next;
        QCOMPARE(next.acquire(profile, runtime, &changed, ""), Result::Primary);
    }

    void activateExisting() {
        using Owner = web::ProfileOwner;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto profile = dir.filePath("profile").toUtf8();
        const auto runtime = dir.filePath("run").toUtf8();
        const auto bbc = web::provider("iplayer");
        const auto other = web::provider("jellyfin");
        QVERIFY(!Owner::activateExisting(profile, runtime, bbc, ""));
        QVERIFY(QDir(dir.path()).isEmpty());
        QStringList tokens;
        bool stopped = false;
        QByteArray fifo;
        {
            Owner active;
            active.onActivate = [&](const std::string &token) { tokens << QString::fromStdString(token); };
            active.onStop = [&] { stopped = true; };
            QCOMPARE(active.acquire(profile, runtime, bbc, ""), Owner::Result::Primary);
            const auto dirs = QDir(dir.filePath("run")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
            QCOMPARE(dirs.size(), 1);
            const auto root = runtime + "/" + dirs.first().toUtf8();
            fifo = root + "/activate-iplayer";
            const auto spoof = *bbc;
            QVERIFY(!Owner::activateExisting(profile, runtime, &spoof, ""));
            QVERIFY(!Owner::activateExisting(profile, runtime, nullptr, ""));
            QVERIFY(!Owner::activateExisting(profile, runtime, other, ""));
            // A second provider's name cannot be linked to the stop pipe.
            QVERIFY(!symlink("release", root + "/activate-jellyfin"));
            QVERIFY(!Owner::activateExisting(profile, runtime, other, ""));
            QVERIFY(!chmod(root, 0750));
            QVERIFY(!Owner::activateExisting(profile, runtime, bbc, ""));
            QVERIFY(!chmod(root, 0700));
            QVERIFY(!chmod(fifo, 0640));
            QVERIFY(!Owner::activateExisting(profile, runtime, bbc, ""));
            QVERIFY(!chmod(fifo, 0600));
            QVERIFY(Owner::activateExisting(profile, runtime, bbc, "local-fixture"));
            QVERIFY(Owner::activateExisting(profile, runtime, bbc, "bad\ninput"));
            g_main_context_iteration(nullptr, false);
            QTRY_COMPARE(tokens, QStringList({"local-fixture", ""}));
            QVERIFY(!stopped);
            QVERIFY(QDir(dir.filePath("profile")).isEmpty());
        }
        // A crash can leave a channel with no reader. Do not wait for one.
        QVERIFY(!mkfifo(fifo, 0600));
        QVERIFY(!Owner::activateExisting(profile, runtime, bbc, ""));
        QVERIFY(!unlink(fifo));
    }

    void exclusiveProfile() {
        using Owner = web::ProfileOwner;
        using Result = Owner::Result;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto profile = dir.filePath("profile").toUtf8();
        const auto runtime = dir.filePath("runtime").toUtf8();
        const auto bbc = web::provider("iplayer");
        auto first = std::make_unique<Owner>();
        QCOMPARE(first->acquire(profile, runtime, bbc, ""), Result::Primary);
        bool release = false;
        int activations = 0;
        first->onStop = [&] { release = true; };
        first->onActivate = [&](const std::string &value) {
            QVERIFY(value.empty());
            ++activations;
        };
        for (int i = 0; i < 20; ++i) {
            Owner duplicate;
            QCOMPARE(duplicate.acquire(profile, runtime, bbc, i % 2 ? "bad\ninput" : ""), Result::Activated);
        }
        g_main_context_iteration(nullptr, false);
        QTRY_COMPARE(activations, 20);
        QVERIFY(!release);
        {
            // The old helper asks the current browser to yield. It cannot
            // open the same data until that process releases its lock.
            Owner helper;
            QCOMPARE(helper.acquire(profile, runtime, nullptr, "", 45), Result::Busy);
        }
        g_main_context_iteration(nullptr, false);
        QTRY_VERIFY(release);
        first.reset();
        Owner helper;
        QCOMPARE(helper.acquire(profile, runtime, nullptr, ""), Result::Primary);
        release = false;
        helper.onStop = [&] { release = true; };
        Owner next;
        QCOMPARE(next.acquire(profile, runtime, bbc, "", 45), Result::Busy);
        g_main_context_iteration(nullptr, false);
        QTRY_VERIFY(release);
        Owner other;
        QCOMPARE(other.acquire(dir.filePath("isolated").toUtf8(), runtime, bbc, ""), Result::Primary);
        QVERIFY(!Owner::validToken(std::string(PIPE_BUF, 'x')));
        QVERIFY(!Owner::validToken(std::string("p\0q", 3)));
    }

    void handoffRequiresReadyDisplay() {
        using Owner = web::ProfileOwner;
        using Result = Owner::Result;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto profile = dir.filePath("profile").toUtf8();
        const auto runtime = dir.filePath("run").toUtf8();
        const auto site = web::provider("jellyfin");
        Owner active;
        int requested = 0, checks = 0, raised = 0;
        active.onStop = [&] { ++requested; };
        active.onActivate = [&](const std::string &) { ++raised; };
        QCOMPARE(active.acquire(profile, runtime, site, ""), Result::Primary);
        auto unavailable = [&] { ++checks; return false; };
        Owner helper;
        helper.beforeHandoff = unavailable;
        QCOMPARE(helper.acquire(profile, runtime, nullptr, ""), Result::NotReady);
        Owner another;
        another.beforeHandoff = unavailable;
        QCOMPARE(another.acquire(profile, runtime, web::provider("iplayer"), ""), Result::NotReady);
        Owner duplicate;
        duplicate.beforeHandoff = unavailable;
        QCOMPARE(duplicate.acquire(profile, runtime, site, ""), Result::Activated);
        g_main_context_iteration(nullptr, false);
        QTRY_COMPARE(raised, 1);
        QCOMPARE(checks, 2);
        QCOMPARE(requested, 0);
    }

    void initialLoadDeadline() {
        // Use the actual GLib sources. A real production deadline is also
        // exercised by the optional private Wayland test.
        auto dispatch = [] {
            QThread::msleep(8);
            while (g_main_context_iteration(nullptr, false)) {}
        };
        int expired = 0;
        web::InitialLoad load(2);
        load.begin([&] {
            ++expired;
            QVERIFY(!load.failed()); // no recursive page on synchronous stop
        });
        load.started();
        dispatch();
        QCOMPARE(expired, 1);
        load.started(); // internal error page
        load.committed();
        dispatch();
        QCOMPARE(expired, 1);
        load.retry("landing"); // user retries, transport hangs again
        load.started();
        dispatch();
        QCOMPARE(expired, 2);
        load.committed(); // alternate content may commit without a fresh start
        load.started();
        load.committed(); // response has arrived, playback can last indefinitely
        dispatch();
        QCOMPARE(expired, 2);
        load.started(); // subsequent programme navigation is not a cold start
        dispatch();
        QCOMPARE(expired, 2);
    }

    void initialLoadManualRetryAfterCommit() {
        auto dispatch = [] {
            QThread::msleep(8);
            while (g_main_context_iteration(nullptr, false)) {}
        };
        int expired = 0;
        web::InitialLoad load(2);
        std::string retry;
        load.begin([&] {
            ++expired;
            retry = load.retryAddress("landing");
            load.cancel(); // stop_loading can synchronously cancel
        });
        load.started();
        load.committed(); // working landing page
        load.started();   // ordinary in-site navigation remains unbounded
        dispatch();
        QCOMPARE(expired, 0);
        QVERIFY(load.failed()); // programme page failed
        QVERIFY(!load.failed()); // no duplicate error document
        QCOMPARE(load.retryAddress("programme"), "programme");
        load.started();
        load.committed(); // local Retry document
        dispatch();
        QCOMPARE(expired, 0);
        load.retry("programme"); // explicit Retry, now the transport stalls
        QVERIFY(load.retrying());
        load.started();
        dispatch();
        QCOMPARE(expired, 1);
        QCOMPARE(retry, "programme");
        load.committed(); // second local Retry document
        load.retry(retry);
        load.started();
        load.committed(); // actual programme page
        QCOMPARE(load.retryAddress("next"), "next");
        QVERIFY(!load.retrying());
        load.started();
        dispatch();
        QCOMPARE(expired, 1);
    }

    void initialLoadRetryRedirectAndCancel() {
        web::InitialLoad load(2);
        load.begin([] { QFAIL("unexpected timeout"); });
        load.started();
        load.committed();
        load.retry("programme");
        load.started();
        QVERIFY(load.failed());
        QCOMPARE(load.retryAddress("temporary-redirect"), "programme");
        load.started();
        load.committed();
        load.retry("programme");
        load.started();
        load.cancel();
        QCOMPARE(load.retryAddress("replacement"), "replacement");
        QVERIFY(!load.retrying());
        load.started(); // a replacement after cancellation stays unbounded
        QThread::msleep(8);
        while (g_main_context_iteration(nullptr, false)) {}
        QVERIFY(load.failed());
        load.started();
        load.committed();
        load.started(); // Back from the local Retry page is not a Retry click
        QThread::msleep(8);
        while (g_main_context_iteration(nullptr, false)) {}
    }

    void initialLoadCancellationAndError() {
        int expired = 0;
        auto dispatch = [] {
            QThread::msleep(8);
            while (g_main_context_iteration(nullptr, false)) {}
        };
        {
            web::InitialLoad load(2);
            load.begin([&] { ++expired; });
            load.cancel(); // replaced before commit
            dispatch();
            QCOMPARE(expired, 0);
            load.started();
            QVERIFY(load.failed()); // actual network failure
            QVERIFY(!load.failed());
            load.started();
            load.committed();
            dispatch();
            QCOMPARE(expired, 0);
            load.started(); // Retry gets a deadline of its own
            dispatch();
            QCOMPARE(expired, 1);
        }
        {
            web::InitialLoad earlyExit(2);
            earlyExit.begin([&] { ++expired; });
        }
        dispatch();
        QCOMPARE(expired, 1);
    }

    void startupAndCrashRecovery() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto profile = dir.filePath("profile");
        const auto runtime = dir.filePath("run");
        auto start = [&](QProcess &child) {
            child.setWorkingDirectory(dir.path());
            child.start(QCoreApplication::applicationFilePath(), {"--profile-owner", profile, runtime});
        };
        QProcess crashed;
        start(crashed);
        QVERIFY(crashed.waitForReadyRead(3000));
        QCOMPARE(crashed.readLine(), QByteArray("primary\n"));
        crashed.kill();
        QVERIFY(crashed.waitForFinished(3000));
        // A crash leaves channel names behind. Reopening must succeed even
        // when several launches race to claim that same profile.
        QProcess launches[6];
        for (auto &child : launches) start(child);
        int primary = 0;
        for (auto &child : launches) {
            QVERIFY(child.waitForFinished(8000) || child.state() == QProcess::NotRunning);
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QCOMPARE(child.exitCode(), 0);
            const auto output = child.readAllStandardOutput();
            if (output == "primary\n") ++primary;
            else QVERIFY(output.isEmpty());
        }
        QCOMPARE(primary, 1);
        web::ProfileOwner owner;
        QCOMPARE(owner.acquire(profile.toUtf8(), runtime.toUtf8(), nullptr, ""),
                 web::ProfileOwner::Result::Primary);
    }

    void formFactorsAndTouch() {
        using namespace web;
        for (auto name : {"Apple TV HD", "AppleTV5,3", "apple,j42d", "Apple,J105a",
                          "apple,j255", "apple,j305", "Apple TV 4K"}) {
            QCOMPARE(hardwareForm(name), Form::TV);
            QCOMPARE(formFactor(nullptr, nullptr, hardwareForm(name)), Form::TV);
            QCOMPARE(formFactor("desktop", "tv", hardwareForm(name)), Form::Desktop);
        }
        QCOMPARE(hardwareForm("Apple iPhone 6"), Form::Phone);
        QCOMPARE(hardwareForm("apple,n61ap"), Form::Phone);
        QCOMPARE(hardwareForm("apple,iPad5,1"), Form::Tablet);
        QCOMPARE(hardwareForm("apple,t7000"), Form::Desktop);
        QCOMPARE(formFactor("tv", "phone", Form::Tablet), Form::TV);
        QCOMPARE(formFactor("phone", "tv", Form::Desktop), Form::Phone);
        QCOMPARE(formFactor("unknown", "tablet", Form::Desktop), Form::Tablet);
        QCOMPARE(formFactor("laptop", nullptr, Form::TV), Form::Laptop);
        QCOMPARE(formFactor(nullptr, nullptr, Form::Desktop), Form::Desktop);
        QVERIFY(fillsScreen(Form::TV) && fillsScreen(Form::Phone) && fillsScreen(Form::Tablet));
        QVERIFY(!fillsScreen(Form::Desktop) && !fillsScreen(Form::Laptop));
        QCOMPARE(windowSize(Form::TV, 1280, 720).width, 1280);
        QCOMPARE(windowSize(Form::Tablet, 768, 1024).height, 1024);
        QCOMPARE(windowSize(Form::Phone, 360, 640).width, 360);
        QCOMPARE(touchZoom(Form::Phone, 390, 844), 1.);
        QCOMPARE(touchZoom(Form::Phone, 750, 1334), 750. / 390.);
        QCOMPARE(touchZoom(Form::Phone, 1334, 750), 750. / 390.);
        QCOMPARE(touchZoom(Form::Tablet, 2048, 1536), 1536. / 800.);
        QCOMPARE(touchZoom(Form::TV, 1280, 720), 1.);
        QVERIFY(windowSize(Form::Laptop, 1024, 600).height < 600);
        QCOMPARE(windowSize(Form::Desktop, 1920, 1080).width, 1280);
        EdgeBack swipe;
        bool back = false;
        QVERIFY(!swipe.event(WPE_EVENT_TOUCH_DOWN, 1, 0, 20, 25, back));
        QVERIFY(swipe.event(WPE_EVENT_TOUCH_DOWN, 2, 0, 8, 25, back));
        QVERIFY(swipe.event(WPE_EVENT_TOUCH_MOVE, 2, 100, 48, 20, back));
        QVERIFY(!back);
        QVERIFY(swipe.event(WPE_EVENT_TOUCH_UP, 2, 200, 112, 27, back));
        QVERIFY(back);
        QVERIFY(swipe.event(WPE_EVENT_TOUCH_DOWN, 3, 350, 12, 25, back));
        QVERIFY(swipe.event(WPE_EVENT_TOUCH_MOVE, 3, 400, 20, 80, back));
        QVERIFY(swipe.event(WPE_EVENT_TOUCH_UP, 3, 500, 126, 25, back));
        QVERIFY(!back);
        QVERIFY(swipe.event(WPE_EVENT_TOUCH_DOWN, 4, 550, 6, 28, back));
        QVERIFY(swipe.event(WPE_EVENT_TOUCH_CANCEL, 4, 600, 142, 25, back));
        QVERIFY(!back);
        QVERIFY(swipe.event(WPE_EVENT_TOUCH_DOWN, 5, 650, 8, 25, back));
        QVERIFY(!swipe.event(WPE_EVENT_TOUCH_DOWN, 6, 700, 60, 30, back));
        QVERIFY(swipe.event(WPE_EVENT_TOUCH_UP, 5, 750, 120, 25, back));
        QVERIFY(!back);
    }

    void navigation() {
        using web::Action;
        using web::action;
        QCOMPARE(action(WPE_KEY_Escape, 0, false, false), Action::Quit);
        QCOMPARE(action(WPE_KEY_Escape, 0, false, true), Action::Back);
        QCOMPARE(action(WPE_KEY_Escape, 0, true, true), Action::Pass);
        QCOMPARE(action(WPE_KEY_BackSpace, 0, false, true), Action::Pass);
        QCOMPARE(action(WPE_KEY_Return, 0, false, true), Action::Pass);
        QCOMPARE(action(WPE_KEY_Left, 0, false, true), Action::Pass);
        QCOMPARE(action(WPE_KEY_Back, 0, false, true), Action::Back);
        QCOMPARE(action(WPE_KEY_Back, 0, false, false), Action::Quit);
        QCOMPARE(action(WPE_KEY_Menu, 0, false, true), Action::Back);
        QCOMPARE(action(WPE_KEY_Menu, 0, true, false), Action::LeaveVideo);
        QCOMPARE(action(WPE_KEY_F11, 0, false, true), Action::ToggleFullscreen);
        QCOMPARE(action(WPE_KEY_Forward, 0, false, true), Action::Forward);
        QCOMPARE(action(WPE_KEY_F5, 0, false, true), Action::Reload);
        QCOMPARE(action(WPE_KEY_Left, WPE_MODIFIER_KEYBOARD_ALT, false, true), Action::Back);
        QCOMPARE(action(WPE_KEY_Right, WPE_MODIFIER_KEYBOARD_ALT, false, true), Action::Forward);
        QCOMPARE(action(WPE_KEY_F4, WPE_MODIFIER_KEYBOARD_ALT, true, false), Action::Quit);
        QCOMPARE(action(WPE_KEY_q, WPE_MODIFIER_KEYBOARD_CONTROL, true, true), Action::Quit);
    }

    void signedOutProbes() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        Backend backend(nullptr, dir.filePath("history.json"));
        QCOMPARE(backend.allServices().size(), std::size(web::sites));
        for (const auto &entry : backend.allServices()) {
            const auto service = entry.toMap();
            const auto url = web::probeUrl(service.value("id").toString().toStdString());
            QVERIFY(url);
            QCOMPARE(QString::fromUtf8(url), service.value("url").toString());
            QCOMPARE(web::page(url, url), "service");
        }
        QVERIFY(!web::probeUrl("non-public"));
        const auto bbc = web::probeUrl("iplayer");
        QCOMPARE(web::page(bbc, "https://www.bbc.co.uk/iplayer?foo=1"), "service");
        QCOMPARE(web::page(bbc, "https://www.bbc.co.uk/iplayer-other"), "other");
        QCOMPARE(web::page(bbc, "https://www.youtube.com/"), "other");
        QCOMPARE(web::page(bbc, nullptr), "other");
        const auto youtube = web::probeUrl("youtube");
        QCOMPARE(web::page(youtube, "https://www.youtube.com/"), "service");
        QCOMPARE(web::page(youtube, "https://www.youtube.com.invalid/"), "other");
        QCOMPARE(web::page(youtube, "https://consent.youtube.com/"), "consent");
    }

    void invalidCli() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto wpe = QCoreApplication::applicationDirPath() + "/streamhub-wpe";
        const QList<QStringList> invalid = {{"--site-check", "unknown"}, {"--site-check", "youtube", "--media-check"},
            {"--url-stdin"}, {"--url-stdin", "unexpected"}, {"--media-check"}, {"--invalid"},
            {"--provider"}, {"--provider", "youtube"}, {"--provider", "../iplayer"},
            {"--activate-stdin", "--url-stdin"}, {"--activate-stdin", "https://test.invalid"},
            {"--provider", "iplayer", "--activate-stdin", "--activate-stdin"},
            {"--title", "--provider", "iplayer"}, {"--provider", "iplayer", "--url-stdin"}, {"--provider", "iplayer", "--title", "private-fixture"},
            {"--provider", "iplayer", "--site-check"}, {"--media-check", "--provider", "iplayer"},
            {"--provider", "custom-a", "--url-stdin"}, {"--provider", "custom-a", "--title", "private-fixture"},
            {"--provider", "custom-a", "--provider", "iplayer"}, {"--site-check", "custom-a"},
            {"--provider", "custom-a", "https://private-fixture.invalid"},
            {"--provider", "iplayer", "--provider", "plex"}, {"--list-providers", "--provider", "iplayer"},
            {"--provider", "https://private-fixture.invalid"}, {"--provider", "iplayer", "https://private-fixture.invalid"},
            {"https://private-fixture.invalid", "--provider", "iplayer"}};
        for (const auto &args : invalid) {
            QProcess child;
            child.setWorkingDirectory(dir.path());
            QProcessEnvironment env;
            env.insert("HOME", dir.path());
            env.insert("XDG_CONFIG_HOME", dir.path());
            env.insert("XDG_RUNTIME_DIR", dir.path());
            child.setProcessEnvironment(env);
            child.start(wpe, args);
            if (args.size() == 1 && args.first() == "--url-stdin") child.write("file:///private-fixture\n");
            child.closeWriteChannel();
            QVERIFY(child.waitForFinished(4000));
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QCOMPARE(child.exitCode(), 2);
            QVERIFY(!child.readAllStandardError().contains("private-fixture"));
        }
    }
#endif
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
#ifdef TEST_WPE_PLATFORM
    if (qEnvironmentVariableIsSet("STREAMHUB_TEST_DISPATCH")) {
        const auto exe = QFileInfo(app.arguments().first()).fileName();
        const auto args = app.arguments().mid(1);
        if ((exe == "streamhub-youtube" || exe == "streamhub") && args.isEmpty()) return 0;
        if (exe == "streamhub-wpe" && (args == QStringList{"--provider", "iplayer"}
                                    || args == QStringList{"--provider", "custom-example-2"})) return 0;
        return 45;
    }
    if (app.arguments().value(1) == "--profile-owner") return ownerStub(app.arguments());
#endif
    if (app.arguments().value(1) == "--stub") return stub(app.arguments());
    if (app.arguments().value(1) == "--fullscreen") return browserStub(app.arguments());
    WebTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "wpe_tests.moc"
