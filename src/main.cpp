// omarchy-streaming — one line on what it does.

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QPainter>
#include <QPixmap>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QStandardPaths>
#include <QSvgRenderer>
#include <QTimer>
#include <QUrl>
#include <clocale>

#ifdef OMARCHY_HAS_WEBENGINE
#include <QtWebEngineQuick/qtwebenginequickglobal.h>
#endif

#include "backend.h"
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
    QFile tmpl(":/omarchy-streaming.svg");
    if (!tmpl.open(QIODevice::ReadOnly))
        return {};
    QString svg = QString::fromUtf8(tmpl.readAll());
    const QColor bg = theme.background();
    const QColor border = theme.colors().value("selection").value<QColor>();
    const QColor accent = theme.accent();
    const QColor cyan = theme.colors().value("cyan").value<QColor>();
    const QColor accent2 = cyan.isValid() ? cyan : accent.lighter(120);
    const QColor shadow = theme.light() ? bg.darker(125) : bg.darker(150);

    svg.replace("#1a1b26", bg.name());
    svg.replace("#3b4261", border.isValid() ? border.name() : bg.lighter(140).name());
    svg.replace("#414868", border.isValid() ? border.name() : bg.lighter(150).name());
    svg.replace("#0e0f17", shadow.name());
    svg.replace("#7aa2f7", accent.name());
    svg.replace("#7dcfff", accent2.name());
    svg.replace("#bb9af7", accent.name());
    return svg.toUtf8();
}

void syncThemedIcon(QGuiApplication &app, const Theme &theme) {
    const QByteArray svg = renderThemedIconSvg(theme);
    if (svg.isEmpty())
        return;

    const QString iconPath = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                             + "/icons/hicolor/scalable/apps/omarchy-streaming.svg";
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
    app.setApplicationName("omarchy-streaming");
    app.setApplicationVersion("0.1.0");

    qmlRegisterType<MpvItem>("OmarchyStreaming", 1, 0, "MpvItem");

    // Matches the window to omarchy-streaming.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("omarchy-streaming");
    app.setWindowIcon(QIcon::fromTheme("omarchy-streaming", QIcon(":/omarchy-streaming.svg")));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    Backend backend;
    if (qEnvironmentVariableIsEmpty("OMARCHY_LOOK_SCREENSHOT")
        && qEnvironmentVariable("QT_QPA_PLATFORM") != "offscreen") {
        syncThemedIcon(app, theme);
        QObject::connect(&theme, &Theme::changed, &app, [&app, &theme] { syncThemedIcon(app, theme); });
    }

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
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
        QTimer::singleShot(0, &backend, [&backend] { backend.loadCategory("Trending"); });
    }

    return app.exec();
}
