#include "mediacontrol.h"

#include "backend.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusObjectPath>

namespace {

constexpr const char *kMprisService = "org.mpris.MediaPlayer2.omarchy-streaming";
constexpr const char *kMprisPath = "/org/mpris/MediaPlayer2";

} // namespace

MediaControl::MediaControl(Backend *backend, QObject *parent)
    : QObject(parent), m_backend(backend) {
    new MprisRootAdaptor(this);
    m_playerAdaptor = new MprisPlayerAdaptor(this);

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        if (bus.registerService(kMprisService) && bus.registerObject(kMprisPath, this))
            m_registered = true;
    }

    if (m_backend) {
        connect(m_backend, &Backend::playingChanged, this, [this] {
            setPlaybackState(m_backend->playing(), false, m_durationSec);
        });
        connect(m_backend, &Backend::currentVideoChanged, this, [this] {
            if (m_playerAdaptor)
                emitMprisPropertiesChanged({{"Metadata", m_playerAdaptor->metadata()}});
        });
    }
}

MediaControl::~MediaControl() {
    updateInhibit(false);
    if (m_registered) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        bus.unregisterObject(kMprisPath);
        bus.unregisterService(kMprisService);
    }
}

void MediaControl::setPlaybackState(bool playing, bool paused, double durationSec) {
    m_playing = playing;
    m_paused = paused;
    if (durationSec > 0.0)
        m_durationSec = durationSec;
    else if (!playing)
        m_durationSec = 0.0;

    updateInhibit(m_playing && !m_paused);

    const QString status = !m_playing ? QStringLiteral("Stopped")
                                      : (m_paused ? QStringLiteral("Paused") : QStringLiteral("Playing"));
    emitMprisPropertiesChanged({
        {"PlaybackStatus", status},
        {"Metadata", m_playerAdaptor ? m_playerAdaptor->metadata() : QVariantMap{}},
    });
}

void MediaControl::updateInhibit(bool active) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return;

    if (active && !m_inhibited) {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            "org.freedesktop.ScreenSaver", "/ScreenSaver",
            "org.freedesktop.ScreenSaver", "Inhibit");
        msg << QStringLiteral("omarchy-streaming") << QStringLiteral("Playing video");
        QDBusPendingCall call = bus.asyncCall(msg);
        auto *watcher = new QDBusPendingCallWatcher(call, this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
            QDBusPendingReply<quint32> reply = *watcher;
            if (reply.isValid()) {
                m_inhibitCookie = reply.value();
                m_inhibited = true;
            }
            watcher->deleteLater();
        });
    } else if (!active && m_inhibited) {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            "org.freedesktop.ScreenSaver", "/ScreenSaver",
            "org.freedesktop.ScreenSaver", "UnInhibit");
        msg << m_inhibitCookie;
        bus.asyncCall(msg);
        m_inhibited = false;
        m_inhibitCookie = 0;
    }
}

void MediaControl::emitMprisPropertiesChanged(const QVariantMap &changed) {
    if (!m_registered)
        return;
    QDBusMessage signal = QDBusMessage::createSignal(
        kMprisPath, "org.freedesktop.DBus.Properties", "PropertiesChanged");
    signal << QStringLiteral("org.mpris.MediaPlayer2.Player") << changed << QStringList{};
    QDBusConnection::sessionBus().send(signal);
}

MprisRootAdaptor::MprisRootAdaptor(MediaControl *parent) : QDBusAbstractAdaptor(parent) {}

void MprisRootAdaptor::Quit() {
    QCoreApplication::quit();
}

MprisPlayerAdaptor::MprisPlayerAdaptor(MediaControl *parent)
    : QDBusAbstractAdaptor(parent), m_control(parent) {}

QString MprisPlayerAdaptor::playbackStatus() const {
    if (!m_control || !m_control->m_playing)
        return QStringLiteral("Stopped");
    return m_control->m_paused ? QStringLiteral("Paused") : QStringLiteral("Playing");
}

QVariantMap MprisPlayerAdaptor::metadata() const {
    QVariantMap meta;
    if (!m_control || !m_control->m_backend || !m_control->m_playing)
        return meta;
    meta.insert("mpris:trackid", QVariant::fromValue(QDBusObjectPath("/org/mpris/MediaPlayer2/Track/1")));
    meta.insert("xesam:title", m_control->m_backend->currentTitle());
    if (!m_control->m_backend->currentChannel().isEmpty())
        meta.insert("xesam:artist", QStringList{m_control->m_backend->currentChannel()});
    if (m_control->m_durationSec > 0.0)
        meta.insert("mpris:length", static_cast<qlonglong>(m_control->m_durationSec * 1000000.0));
    return meta;
}

bool MprisPlayerAdaptor::canGoNext() const {
    return m_control && m_control->m_backend && m_control->m_backend->results().size() > 1;
}

bool MprisPlayerAdaptor::canGoPrevious() const {
    return m_control && m_control->m_backend && m_control->m_backend->results().size() > 1;
}

void MprisPlayerAdaptor::Next() {
    if (m_control) emit m_control->nextRequested();
}

void MprisPlayerAdaptor::Previous() {
    if (m_control) emit m_control->previousRequested();
}

void MprisPlayerAdaptor::Pause() {
    if (m_control && m_control->m_playing && !m_control->m_paused)
        emit m_control->playPauseRequested();
}

void MprisPlayerAdaptor::Play() {
    if (m_control && m_control->m_playing && m_control->m_paused)
        emit m_control->playPauseRequested();
}

void MprisPlayerAdaptor::PlayPause() {
    if (m_control && m_control->m_playing)
        emit m_control->playPauseRequested();
}

void MprisPlayerAdaptor::Stop() {
    if (m_control && m_control->m_playing)
        emit m_control->stopRequested();
}

void MprisPlayerAdaptor::Seek(qlonglong offsetUsec) {
    if (m_control && m_control->m_playing)
        emit m_control->seekRequested(static_cast<double>(offsetUsec) / 1000000.0);
}
