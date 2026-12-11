// omarchy-streaming — one line on what it does.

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
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlNetworkAccessManagerFactory>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QStandardPaths>
#include <QSvgRenderer>
#include <QTimer>
#include <QUrl>
#include <clocale>

#ifdef OMARCHY_HAS_WEBENGINE
#include <QtWebEngineCore/QWebEngineScript>
#include <QtWebEngineQuick/QQuickWebEngineProfile>
#include <QtWebEngineQuick/qtwebenginequickglobal.h>
#endif

#include "backend.h"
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

void syncThemedIcon(QGuiApplication &app, const Theme &theme) {
    const QByteArray svg = renderThemedIconSvg(theme);
    if (svg.isEmpty())
        return;

    const QString iconPath = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                             + "/icons/hicolor/scalable/apps/streamhub.svg";
    if (QDir().mkpath(QFileInfo(iconPath).absolutePath())) {
        QFile out(iconPath);
        if (out.open(QIODevice::WriteOnly | QIODevice::Truncate))
            out.write(svg);
    }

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
    // Embedded libmpv uses OpenGL FBO rendering inside Qt Quick.
    // Skip forcing OpenGL during offscreen screenshot capture so Qt's software
    // renderer can grab the window without a GPU/display.
    if (qEnvironmentVariableIsEmpty("OMARCHY_LOOK_SCREENSHOT")
        && qEnvironmentVariable("QT_QPA_PLATFORM") != "offscreen") {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
#ifdef OMARCHY_HAS_WEBENGINE
        configureWebEngineEnvironment();
        QtWebEngineQuick::initialize();
#endif
    }

    QGuiApplication app(argc, argv);
    std::setlocale(LC_NUMERIC, "C");
    app.setApplicationName("streamhub");
    app.setApplicationVersion("0.1.0");

    qmlRegisterType<MpvItem>("OmarchyStreaming", 1, 0, "MpvItem");

    // Matches the window to streamhub.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("streamhub");
    app.setWindowIcon(QIcon::fromTheme("streamhub", QIcon(":/streamhub.svg")));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    Backend backend;
    const QStringList cliArgs = app.arguments();
    if (cliArgs.contains("--tv") || cliArgs.contains("--fullscreen")
        || backend.makaseMode() == QStringLiteral("tv")) {
        backend.setTvMode(true);
    }
    if (qEnvironmentVariableIsEmpty("OMARCHY_LOOK_SCREENSHOT")
        && qEnvironmentVariable("QT_QPA_PLATFORM") != "offscreen") {
        syncThemedIcon(app, theme);
        QObject::connect(&theme, &Theme::changed, &app, [&app, &theme] { syncThemedIcon(app, theme); });

        auto *mediaControl = new MediaControl(&backend, &app);
        QObject::connect(&backend, &Backend::playbackStateReported, mediaControl, &MediaControl::setPlaybackState);
        QObject::connect(mediaControl, &MediaControl::playPauseRequested, &backend, &Backend::mprisPlayPause);
        QObject::connect(mediaControl, &MediaControl::stopRequested, &backend, &Backend::mprisStop);
        QObject::connect(mediaControl, &MediaControl::seekRequested, &backend, &Backend::mprisSeek);
        QObject::connect(mediaControl, &MediaControl::nextRequested, &backend, &Backend::playNext);
        QObject::connect(mediaControl, &MediaControl::previousRequested, &backend, &Backend::playPrevious);
    }

    QQmlApplicationEngine engine;
    CachingNetworkFactory networkFactory;
    engine.setNetworkAccessManagerFactory(&networkFactory);
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
#ifdef OMARCHY_HAS_WEBENGINE
    if (backend.webEngineAvailable()) {
        auto *webProfile = new QQuickWebEngineProfile(&app);
        webProfile->setStorageName(QStringLiteral("streamhub"));
        webProfile->setOffTheRecord(false);
        webProfile->setPersistentCookiesPolicy(QQuickWebEngineProfile::ForcePersistentCookies);
        webProfile->setHttpUserAgent(
            QStringLiteral("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
                           "(KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36"));

        QWebEngineScript initScript;
        initScript.setName(QStringLiteral("streamhub-init"));
        initScript.setInjectionPoint(QWebEngineScript::DocumentCreation);
        initScript.setWorldId(QWebEngineScript::MainWorld);
        initScript.setRunsOnSubFrames(false);
        initScript.setSourceCode(QStringLiteral(
            "(() => {\n"
            "  const injectStyle = () => {\n"
            "    if (document.getElementById('streamhub-css')) return;\n"
            "    let css = '::-webkit-scrollbar{display:none!important;width:0!important;height:0!important;}'\n"
            "            + '*{scrollbar-width:none!important;}';\n"
            "    if (location.hostname.endsWith('bbc.co.uk') && location.pathname.startsWith('/iplayer')) {\n"
            "      css += '#orbit-header,#orb-banner,#orb-footer,.orbit-footer,'\n"
            "           + '[data-bbc-container=\"nav\"],.orb-nav-section{display:none!important;}';\n"
            "    }\n"
            "    const s = document.createElement('style');\n"
            "    s.id = 'streamhub-css';\n"
            "    s.textContent = css;\n"
            "    (document.head || document.documentElement).appendChild(s);\n"
            "  };\n"
            "  injectStyle();\n"
            "  document.addEventListener('DOMContentLoaded', injectStyle, { once: true });\n"
            "  if (!window.__streamhubAutoFs) {\n"
            "    window.__streamhubAutoFs = true;\n"
            "    document.addEventListener('play', (e) => {\n"
            "      const v = e.target;\n"
            "      if (!v || v.tagName !== 'VIDEO' || document.fullscreenElement) return;\n"
            "      if (v.muted || (v.videoWidth && v.videoWidth < 320)) return;\n"
            "      const target = v.closest('#smp-wrapper, .p_playerContainer, .webPlayerUIContainer, .watch-video, [data-testid=\"player-container\"]') || v;\n"
            "      if (target && target.requestFullscreen) target.requestFullscreen().catch(() => {});\n"
            "    }, true);\n"
            "  }\n"
            "})();\n"));
        QMetaObject::invokeMethod(reinterpret_cast<QObject *>(webProfile->userScripts()),
                                  "insert", Q_ARG(QWebEngineScript, initScript));
        engine.rootContext()->setContextProperty("webProfile", webProfile);
    }
#endif
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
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
    } else {
        QTimer::singleShot(0, &backend, [&backend] {
            backend.loadCategory(backend.cookieBrowser().isEmpty() ? "Trending" : "Home");
        });
    }

    return app.exec();
}
