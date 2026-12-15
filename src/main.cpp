#include "deviceprofile.h"
#include "providercli.h"
// StreamHub and the direct native YouTube entry share one playback owner.

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QNetworkAccessManager>
#include <QNetworkDiskCache>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlError>
#include <QQmlNetworkAccessManagerFactory>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QStandardPaths>
#include <QSvgRenderer>
#include <QTimer>
#include <QUrl>
#include <clocale>
#include <cstring>
#include <cstdio>

#ifdef OMARCHY_HAS_WEBENGINE
#include <QtWebEngineQuick/QQuickWebEngineProfile>
#include <QtWebEngineQuick/qtwebenginequickglobal.h>
#endif

#include "backend.h"
#include "waylandidle.h"
#include "mediacontrol.h"
#include "mpvitem.h"
#include "theme.h"
#include "translator.h"

namespace {

#ifdef OMARCHY_HAS_WEBENGINE
void configureWebEngineEnvironment() {
    QString flags = qEnvironmentVariable("QTWEBENGINE_CHROMIUM_FLAGS");
    auto addFlag = [&](const QString &flag) {
        if (!flags.contains(flag)) {
            if (!flags.isEmpty())
                flags += ' ';
            flags += flag;
        }
    };

    // Locate Widevine CDM for Netflix / Prime Video / Disney+ / Max on x86_64 and arm64.
    if (!flags.contains("--widevine-path")) {
        const QString home = QDir::homePath();
        const QStringList candidates = {
            "/opt/google/chrome/WidevineCdm/_platform_specific/linux_x64/libwidevinecdm.so",
            "/opt/google/chrome-beta/WidevineCdm/_platform_specific/linux_x64/libwidevinecdm.so",
            "/usr/lib/chromium/WidevineCdm/_platform_specific/linux_x64/libwidevinecdm.so",
            "/opt/brave.com/brave/WidevineCdm/_platform_specific/linux_x64/libwidevinecdm.so",
            "/opt/vivaldi/WidevineCdm/_platform_specific/linux_x64/libwidevinecdm.so",
            "/usr/lib/qt6/plugins/ppapi/libwidevinecdm.so",
            "/opt/WidevineCdm/_platform_specific/linux_arm64/libwidevinecdm.so",
            home + "/.local/share/streamhub/widevine/libwidevinecdm.so",
            home + "/.local/share/stream/widevine/libwidevinecdm.so",
            home + "/.local/share/omarchy-streaming/widevine/libwidevinecdm.so",
        };
        for (const QString &path : candidates) {
            if (QFileInfo::exists(path)) {
                addFlag(QString("--widevine-path=%1").arg(path));
                break;
            }
        }
    }

    addFlag("--autoplay-policy=no-user-gesture-required");
    addFlag("--enable-features=VaapiVideoDecodeLinuxGL");
    qputenv("QTWEBENGINE_CHROMIUM_FLAGS", flags.toUtf8());
}
#endif

QByteArray renderThemedIconSvg(const Theme &theme) {
    QFile tmpl(":/streamhub.svg");
    if (!tmpl.open(QIODevice::ReadOnly))
        return {};
    QString svg = QString::fromUtf8(tmpl.readAll());
    svg.replace("#f2f2f2", theme.foreground().name());
    svg.replace("#7ba7f7", theme.accent().name());
    return svg.toUtf8();
}

void setThemedWindowIcon(QGuiApplication &app, const Theme &theme) {
    const QByteArray svg = renderThemedIconSvg(theme);
    if (svg.isEmpty())
        return;

    // Only tint the window. The desktop icon belongs to the installer or
    // to the user's icon theme, and may have been customized independently.
    QSvgRenderer renderer(svg);
    if (renderer.isValid()) {
        QPixmap pm(128, 128);
        pm.fill(Qt::transparent);
        QPainter painter(&pm);
        renderer.render(&painter);
        app.setWindowIcon(QIcon(pm));
    }
}

class CachingNetworkFactory : public QQmlNetworkAccessManagerFactory {
public:
    QNetworkAccessManager *create(QObject *parent) override {
        auto *nam = new QNetworkAccessManager(parent);
        // A stalled CDN response must release its connection slot.
        nam->setTransferTimeout(10000);
        auto *cache = new QNetworkDiskCache(nam);
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/thumbs";
        QDir().mkpath(dir);
        cache->setCacheDirectory(dir);
        cache->setMaximumCacheSize(64LL * 1024 * 1024);
        nam->setCache(cache);
        return nam;
    }
};

} // namespace

int main(int argc, char *argv[]) {
    if (argc > 1 && !std::strcmp(argv[1], "apps")) {
        QCoreApplication app(argc, argv);
        app.setApplicationName("streamhub");
        return runProviderCli(app.arguments().mid(2));
    }
    // In the small ARM package the app launchers share the same executable.
    // Decide before creating a GUI, profile or browser runtime.
#ifdef STREAMHUB_YOUTUBE
    bool youtube = true;
#else
    bool youtube = QFileInfo(QString::fromLocal8Bit(argv[0])).fileName() == "streamhub-youtube";
#endif
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--youtube")) youtube = true;
        if (!std::strcmp(argv[i], "--help") || !std::strcmp(argv[i], "-h")) {
            std::puts("StreamHub [--youtube] [--tv] [--fullscreen] [--resume-latest] [--stats]\n"
                      "streamhub apps --help   Manage provider launchers");
            return 0;
        }
    }

    // Embedded libmpv uses OpenGL FBO rendering inside Qt Quick.
    // Skip forcing OpenGL during offscreen screenshot capture so Qt's software
    // renderer can grab the window without a GPU/display.
    if (qEnvironmentVariableIsEmpty("OMARCHY_LOOK_SCREENSHOT")
        && qEnvironmentVariable("QT_QPA_PLATFORM") != "offscreen") {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
#ifdef OMARCHY_HAS_WEBENGINE
        if (!youtube && !device::smallArm()) {
            configureWebEngineEnvironment();
            QtWebEngineQuick::initialize();
        }
#endif
    }

    QGuiApplication app(argc, argv);
    std::setlocale(LC_NUMERIC, "C");
    app.setApplicationName("streamhub");
    app.setApplicationVersion("0.1.0");

    qmlRegisterType<MpvItem>("OmarchyStreaming", 1, 0, "MpvItem");

    // Keep the cache namespace and user library shared across both entries.
    const auto identify = [&app](bool native) {
        const auto id = native ? QStringLiteral("org.omarchy.streamhub-youtube") : QStringLiteral("streamhub");
        app.setDesktopFileName(id);
        app.setApplicationDisplayName(native ? QStringLiteral("YouTube") : QStringLiteral("StreamHub"));
        app.setWindowIcon(QIcon::fromTheme(id, QIcon(native ? ":/icons/youtube.svg" : ":/streamhub.svg")));
    };
    identify(youtube);

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    const QStringList cliArgs = app.arguments();
    const bool resume = cliArgs.contains("--resume-latest");
    const bool benchmark = qEnvironmentVariableIsSet("STREAMHUB_BENCH_FILE");
    const bool offline = !qEnvironmentVariableIsEmpty("OMARCHY_LOOK_SCREENSHOT")
        || qEnvironmentVariable("QT_QPA_PLATFORM") == "offscreen";
    const bool connectedLaunch = !offline && !benchmark;
    const bool requestTv = cliArgs.contains("--tv") || cliArgs.contains("--fullscreen");
    enum class Activation { Absent, Delivered, Unconfirmed };
    const auto activateExisting = [youtube, resume, requestTv] {
        auto bus = QDBusConnection::sessionBus();
        if (!bus.isConnected()) return Activation::Absent;
        // Only fall through on an unavailable method. A late reply must
        // never replay a resume command on the same player.
        for (const auto *method : {"ActivateTV", "ActivateApp", "Activate"}) {
            if (!requestTv && !std::strcmp(method, "ActivateTV")) continue;
            auto request = QDBusMessage::createMethodCall("org.mpris.MediaPlayer2.streamhub",
                "/org/mpris/MediaPlayer2", "org.omarchy.StreamHub", method);
            request.setAutoStartService(false);
            if (std::strcmp(method, "Activate")) request << youtube;
            request << resume;
            const auto reply = bus.call(request, QDBus::Block, 1600);
            if (reply.type() == QDBusMessage::ReplyMessage) return Activation::Delivered;
            if (reply.errorName() == "org.freedesktop.DBus.Error.ServiceUnknown" ||
                reply.errorName() == "org.freedesktop.DBus.Error.NameHasNoOwner") return Activation::Absent;
            if (reply.errorName() != "org.freedesktop.DBus.Error.UnknownMethod") break;
        }
        return Activation::Unconfirmed;
    };
    if (connectedLaunch) {
        const auto delivered = activateExisting();
        if (delivered == Activation::Delivered) return 0;
        if (delivered == Activation::Unconfirmed) {
            qWarning("StreamHub did not confirm activation");
            return 1;
        }
    }

    Theme theme;
    Backend backend(nullptr, {}, nullptr, youtube);
    QObject::connect(&backend, &Backend::youtubeModeChanged, &app, [&] {
        identify(backend.youtubeMode());
    });
    MediaControl *mediaControl = nullptr;
    if (device::tv() || cliArgs.contains("--fullscreen")
        || backend.formFactor() == QStringLiteral("tv")) {
        backend.setTvMode(true);
    }
    if (!offline && !benchmark) {
        if (!youtube) setThemedWindowIcon(app, theme);
        QObject::connect(&theme, &Theme::changed, &app, [&app, &theme, &backend] {
            if (!backend.youtubeMode()) setThemedWindowIcon(app, theme);
        });

        mediaControl = new MediaControl(&backend, &app);
        // Rapid launches can both arrive before either registered on the bus.
        if (connectedLaunch && !mediaControl->registered() && QDBusConnection::sessionBus().isConnected()) {
            if (activateExisting() == Activation::Delivered) return 0;
            qWarning("StreamHub could not acquire the playback service");
            return 1;
        }
        QObject::connect(mediaControl, &MediaControl::playPauseRequested, &backend, &Backend::mprisPlayPause);
        QObject::connect(mediaControl, &MediaControl::stopRequested, &backend, &Backend::mprisStop);
        QObject::connect(mediaControl, &MediaControl::seekRequested, &backend, &Backend::mprisSeek);
        QObject::connect(mediaControl, &MediaControl::nextRequested, &backend, &Backend::playNext);
        QObject::connect(mediaControl, &MediaControl::previousRequested, &backend, &Backend::playPrevious);
    }

    CachingNetworkFactory networkFactory;
    QQmlApplicationEngine engine;
    engine.setNetworkAccessManagerFactory(&networkFactory);
    // Image download errors can include the complete signed URL. Preserve
    // local layout diagnostics without copying a remote query into the journal.
    engine.setOutputWarningsToStandardError(false);
    QObject::connect(&engine, &QQmlEngine::warnings, &engine, [](const QList<QQmlError> &warnings) {
        for (const auto &warning : warnings) {
            const auto message = warning.toString();
            if (message.contains("://"))
                qWarning("StreamHub: remote resource warning (address omitted)");
            else
                qWarning().noquote() << message;
        }
    });
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
#ifdef OMARCHY_HAS_WEBENGINE
    if (!offline && !benchmark && backend.webEngineAvailable()) {
        // Creating the profile starts Chromium workers. Only the embedded
        // pane needs them. Keep one profile across successive pane loads.
        qmlRegisterSingletonType<QQuickWebEngineProfile>("OmarchyStreaming", 1, 0, "StreamingProfile",
            [](QQmlEngine *, QJSEngine *) -> QObject * {
                auto *profile = new QQuickWebEngineProfile(qApp);
                QQmlEngine::setObjectOwnership(profile, QQmlEngine::CppOwnership);
                profile->setStorageName(QStringLiteral("streamhub"));
                profile->setOffTheRecord(false);
                profile->setPersistentCookiesPolicy(QQuickWebEngineProfile::ForcePersistentCookies);
                profile->setHttpUserAgent(
                    QStringLiteral("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
                                   "(KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36"));
                return profile;
            });
    }
#endif
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    auto *playbackWindow = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    if (playbackWindow) {
        QObject::connect(playbackWindow, &QWindow::activeChanged, &backend, [playbackWindow, &backend] {
            if (playbackWindow->isActive()) backend.windowActivated();
        });
    }
    if (!offline && playbackWindow) {
        auto *activity = new PlaybackActivity(playbackWindow, &backend);
        if (mediaControl)
            QObject::connect(activity, &PlaybackActivity::activeChanged, mediaControl, &MediaControl::updateInhibit);
    }
    if (mediaControl && playbackWindow) {
        auto *window = playbackWindow;
        // A workspace change and the next D-Bus launch can arrive out of
        // order. Qt may still report an active window until the Wayland
        // leave event arrives. Treat the grace period as a deadline to
        // observe that event, not a fixed delay before raising the window.
        auto *refocus = new QTimer(window);
        refocus->setSingleShot(true);
        QObject::connect(window, &QWindow::activeChanged, refocus, [window, refocus] {
            if (!refocus->isActive()) return;
            if (window->isActive()) refocus->stop();
            else refocus->start(0);
        });
        QObject::connect(refocus, &QTimer::timeout, window, [window] {
            if (window->isActive() || !window->isVisible()) return;
            const auto pid = QString::number(QCoreApplication::applicationPid());
            if (qEnvironmentVariableIsSet("SWAYSOCK"))
                QProcess::startDetached("swaymsg", {"-q", "[pid=" + pid + "]", "focus"});
            else if (qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE"))
                QProcess::startDetached("hyprctl", {"dispatch", "focuswindow", "pid:" + pid});
            else if (!QStandardPaths::findExecutable("wlrctl").isEmpty())
                QProcess::startDetached("wlrctl", {"toplevel", "focus",
                    "app_id:" + QGuiApplication::desktopFileName()});
        });
        QObject::connect(mediaControl, &MediaControl::activateRequested, &backend, [window, &backend, refocus](bool resume) {
            backend.viewRaised();
            if (backend.tvMode() && window->visibility() != QWindow::FullScreen) window->showFullScreen();
            else if (!window->isVisible() || window->visibility() == QWindow::Minimized) window->showNormal();
            window->requestActivate();
            if (QGuiApplication::platformName().startsWith("wayland")) {
                if (!window->isActive()) refocus->start(0);
                else if (!refocus->isActive()) refocus->start(90);
            }
            if (resume) backend.resumeLatest();
        });
    }

    bool timedRunFinished = false;
    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2) {
            window->showNormal();
            window->resize(size[0].toInt(), size[1].toInt());
        }
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") != 0
                        || !shortcut->property("enabled").toBool() || key.isEmpty()) continue;
                    QVariantList sequences = shortcut->property("sequences").toList();
                    sequences.append(shortcut->property("sequence"));
                    for (const auto &sequence : sequences) {
                        if (QKeySequence(sequence.toString()) != key) continue;
                        QMetaObject::invokeMethod(shortcut, "activated");
                        return;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    } else if (qEnvironmentVariableIsSet("STREAMHUB_BENCH_FILE")) {
        const auto path = qEnvironmentVariable("STREAMHUB_BENCH_FILE");
        if (!QFileInfo(path).isFile()) return 2;
        backend.playVideo(QUrl::fromLocalFile(path).toString(), "Benchmark", {}, {});
        const int seconds = qEnvironmentVariableIntValue("STREAMHUB_BENCH_SECONDS");
        const int millis = seconds >= 17 && seconds <= 7200 ? seconds * 1000 : 15500;
        // A late Menu/close can leave enough samples for a passing score.
        // Only a full run counts, including when the window is closed directly.
        QObject::connect(&backend, &Backend::playingChanged, &app, [&backend] {
            if (!backend.playing()) QCoreApplication::exit(3);
        });
        QTimer::singleShot(millis, Qt::PreciseTimer, &app, [&timedRunFinished] {
            timedRunFinished = true;
            QCoreApplication::quit();
        });
    } else {
        QTimer::singleShot(0, &backend, [&backend, resume] {
            if (resume && backend.resumeLatest()) return;
            backend.loadCategory(backend.cookieBrowser().isEmpty() ? "Trending" : "Home");
        });
    }

    const int result = app.exec();
    backend.stopPlayback();
    return benchmark && !timedRunFinished && result == 0 ? 3 : result;
}
