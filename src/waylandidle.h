#pragma once

#include <QObject>
#include <QTimer>

class Backend;
class QWindow;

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
