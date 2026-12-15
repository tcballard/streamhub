#pragma once

#include <QObject>
#include <QTimer>

class Backend;
class QWindow;
struct wl_callback;

// One compositor-ordered focus check per explicit request. A later
// workspace change must never cause StreamHub to raise itself again.
class WindowActivation final : public QObject {
public:
    explicit WindowActivation(QWindow *window);
    ~WindowActivation() override;
    void request();

private:
    void cancel();
    QWindow *window;
    QTimer check;
    wl_callback *pending = nullptr;
};

// One decision for both the Wayland surface and the D-Bus screen saver.
// Metadata, buffering notifications and foregrounding alone never acquire a hold.
class PlaybackActivity final : public QObject {
    Q_OBJECT
public:
    PlaybackActivity(QWindow *window, Backend *backend, int timeoutMs = 12000);

signals:
    void activeChanged(bool active);

private:
    void clear();
    QTimer recent;
    bool running = false;
};
