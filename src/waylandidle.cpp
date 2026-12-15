#include "waylandidle.h"
#include "backend.h"
#include <QGuiApplication>
#include <QProcess>
#include <QStandardPaths>
#include <QWindow>

#ifdef STREAMHUB_WAYLAND_DISPLAY
#include <QtGui/qguiapplication_platform.h>
#include <wayland-client.h>
#endif
#ifdef STREAMHUB_WAYLAND_IDLE
#include <qpa/qplatformwindow_p.h>
#include "streamhub-idle.h"
#ifdef STREAMHUB_WAYLAND_IDENTITY
#include "streamhub-xdg.h"
#endif
#include <cstring>

namespace {
using NativeWindow = QNativeInterface::Private::QWaylandWindow;
class PlaybackWindow final : public QObject {
    NativeWindow *native;
    wl_registry *registry;
    zwp_idle_inhibit_manager_v1 *manager = nullptr;
    zwp_idle_inhibitor_v1 *inhibitor = nullptr;
    bool active = false;
    uint32_t managerId = 0;

    void release() {
        if (inhibitor) zwp_idle_inhibitor_v1_destroy(inhibitor);
        inhibitor = nullptr;
    }
    void update() {
        if (!active || !native || !manager || !native->surface()) {
            release();
            return;
        }
        if (!inhibitor)
            inhibitor = zwp_idle_inhibit_manager_v1_create_inhibitor(manager, native->surface());
    }
    static void global(void *data, wl_registry *reg, uint32_t id, const char *name, uint32_t) {
        auto *self = static_cast<PlaybackWindow *>(data);
        if (self->manager || std::strcmp(name, zwp_idle_inhibit_manager_v1_interface.name)) return;
        self->managerId = id;
        self->manager = static_cast<zwp_idle_inhibit_manager_v1 *>(
            wl_registry_bind(reg, id, &zwp_idle_inhibit_manager_v1_interface, 1));
        self->update();
    }
    static void removed(void *data, wl_registry *, uint32_t id) {
        auto *self = static_cast<PlaybackWindow *>(data);
        if (id != self->managerId || !self->manager) return;
        self->release();
        zwp_idle_inhibit_manager_v1_destroy(self->manager);
        self->manager = nullptr;
    }
public:
    PlaybackWindow(PlaybackActivity *activity, NativeWindow *n, wl_display *display)
        : QObject(activity), native(n), registry(wl_display_get_registry(display)) {
        static const wl_registry_listener listener = {global, removed};
        wl_registry_add_listener(registry, &listener, this);
        connect(activity, &PlaybackActivity::activeChanged, this, [this](bool enabled) {
            active = enabled;
            update();
        });
        connect(n, &NativeWindow::surfaceCreated, this, &PlaybackWindow::update);
        connect(n, &NativeWindow::surfaceDestroyed, this, &PlaybackWindow::release);
        connect(n, &QObject::destroyed, this, [this] { native = nullptr; release(); });
    }
    ~PlaybackWindow() override {
        release();
        if (manager) zwp_idle_inhibit_manager_v1_destroy(manager);
        wl_registry_destroy(registry);
    }
};
}

#endif

WindowActivation::WindowActivation(QWindow *window) : QObject(window), window(window) {
    check.setSingleShot(true);
    connect(&check, &QTimer::timeout, this, [window] {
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
}

WindowActivation::~WindowActivation() { cancel(); }

void WindowActivation::cancel() {
    check.stop();
#ifdef STREAMHUB_WAYLAND_DISPLAY
    if (pending) wl_callback_destroy(pending);
    pending = nullptr;
#endif
}

void WindowActivation::request() {
    cancel();
    window->requestActivate();
    if (!QGuiApplication::platformName().startsWith("wayland")) return;
#ifdef STREAMHUB_WAYLAND_DISPLAY
    // A D-Bus activation can overtake the compositor's keyboard leave.
    // Fence already queued events without blocking the UI or watching for
    // future focus changes. Qt processes the resulting state on its next turn.
    auto *app = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    if (window->isActive() && app && app->display()) {
        static const wl_callback_listener listener = {
            [](void *data, wl_callback *callback, uint32_t) {
                auto *self = static_cast<WindowActivation *>(data);
                wl_callback_destroy(callback);
                self->pending = nullptr;
                self->check.start(0);
            }
        };
        pending = wl_display_sync(app->display());
        if (pending && wl_callback_add_listener(pending, &listener, this) == 0) {
            wl_display_flush(app->display());
            return;
        }
        cancel();
    }
#endif
    check.start(0);
}

PlaybackActivity::PlaybackActivity(QWindow *window, Backend *backend, int timeoutMs)
    : QObject(window) {
    recent.setSingleShot(true);
    recent.setInterval(timeoutMs);
    connect(&recent, &QTimer::timeout, this, [this] { emit activeChanged(false); });
    connect(backend, &Backend::playbackStateReported, this, [this](bool playing, bool paused, double) {
        running = playing && !paused;
        if (!running) clear();
    });
    connect(backend, &Backend::playingChanged, this, [this, backend] {
        if (!backend->playing()) {
            running = false;
            clear();
        }
    });
    connect(backend, &Backend::streamReady, this, &PlaybackActivity::clear);
    connect(backend, &Backend::playbackProgress, this, [this, window] {
        if (!running || !window->isVisible() || window->visibility() == QWindow::Minimized) return;
        const bool renew = recent.isActive();
        recent.start();
        if (!renew) emit activeChanged(true);
    });
    connect(window, &QWindow::visibilityChanged, this, [this](QWindow::Visibility visibility) {
        if (visibility == QWindow::Hidden || visibility == QWindow::Minimized) clear();
    });
    connect(window, &QObject::destroyed, this, &PlaybackActivity::clear);
#ifdef STREAMHUB_WAYLAND_IDLE
    auto *app = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    if (app && app->display()) {
        if (auto *native = window->nativeInterface<NativeWindow>()) {
            new PlaybackWindow(this, native, app->display());
#ifdef STREAMHUB_WAYLAND_IDENTITY
            // Qt assigns the app ID only at initial map. Keep the mapped
            // surface, OpenGL context and active video through handoffs.
            auto identify = [native] {
                if (auto *top = native->surfaceRole<xdg_toplevel>()) {
                    xdg_toplevel_set_app_id(top, QGuiApplication::desktopFileName().toUtf8().constData());
                    xdg_toplevel_set_title(top, QGuiApplication::applicationDisplayName().toUtf8().constData());
                }
            };
            connect(backend, &Backend::youtubeModeChanged, native, identify, Qt::QueuedConnection);
            connect(native, &NativeWindow::surfaceRoleCreated, native, identify, Qt::QueuedConnection);
#endif
        }
    }
#endif
}

void PlaybackActivity::clear() {
    if (!recent.isActive()) return;
    recent.stop();
    emit activeChanged(false);
}
