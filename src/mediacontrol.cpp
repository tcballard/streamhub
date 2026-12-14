#include "mediacontrol.h"

#include "backend.h"

#include <QCoreApplication>
#include <cmath>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusObjectPath>
#include <QRandomGenerator>
#include <QRegularExpression>

namespace {

constexpr const char *kMprisService = "org.mpris.MediaPlayer2.streamhub";
constexpr const char *kMprisPath = "/org/mpris/MediaPlayer2";

} // namespace

MediaControl::MediaControl(Backend *backend, QObject *parent)
    : QObject(parent), m_backend(backend) {
    new MprisRootAdaptor(this);
    m_playerAdaptor = new MprisPlayerAdaptor(this);

    QDBusConnection bus = QDBusConnection::sessionBus();
    new TvActivationAdaptor(this, backend, bus);
    if (bus.isConnected()) {
        if (bus.registerObject(kMprisPath, this)) {
            m_registered = bus.registerService(kMprisService);
            if (!m_registered) bus.unregisterObject(kMprisPath);
        }
    }

    if (m_backend) {
        connect(m_backend, &Backend::playbackStateReported, this, &MediaControl::setPlaybackState);
        connect(m_backend, &Backend::controlsChanged, this, &MediaControl::publishState);
        connect(m_backend, &Backend::resultsChanged, this, &MediaControl::publishState);
        connect(m_backend, &Backend::currentVideoChanged, this, &MediaControl::publishState);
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

    publishState();
}

void MediaControl::publishState() {
    const auto status = m_playerAdaptor->playbackStatus();
    const auto metadata = m_playerAdaptor->metadata();
    QVariantMap changed;
    if (status != m_lastStatus) {
        m_lastStatus = status;
        changed.insert("PlaybackStatus", status);
    }
    if (metadata != m_lastMetadata) {
        m_lastMetadata = metadata;
        changed.insert("Metadata", metadata);
    }
    const QVariantMap capabilities{
        {"CanPlay", m_playerAdaptor->canPlay()}, {"CanPause", m_playerAdaptor->canPause()},
        {"CanSeek", m_playerAdaptor->canSeek()}, {"CanGoNext", m_playerAdaptor->canGoNext()},
        {"CanGoPrevious", m_playerAdaptor->canGoPrevious()}, {"Rate", m_playerAdaptor->rate()},
        {"Volume", m_playerAdaptor->volume()}
    };
    for (auto i = capabilities.cbegin(); i != capabilities.cend(); ++i)
        if (m_lastCapabilities.value(i.key()) != i.value()) changed.insert(i.key(), i.value());
    m_lastCapabilities = capabilities;
    if (!changed.isEmpty()) emitMprisPropertiesChanged(changed);
}

void MediaControl::updateInhibit(bool active) {
    m_inhibitRequested = active;
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return;

    if (active && !m_inhibited && !m_inhibitPending) {
        m_inhibitPending = true;
        QDBusMessage msg = QDBusMessage::createMethodCall(
            "org.freedesktop.ScreenSaver", "/ScreenSaver",
            "org.freedesktop.ScreenSaver", "Inhibit");
        msg << QStringLiteral("streamhub") << QStringLiteral("Playing video");
        QDBusPendingCall call = bus.asyncCall(msg);
        auto *watcher = new QDBusPendingCallWatcher(call, this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
            m_inhibitPending = false;
            QDBusPendingReply<quint32> reply = *watcher;
            if (reply.isValid()) {
                m_inhibitCookie = reply.value();
                m_inhibited = true;
                if (!m_inhibitRequested) updateInhibit(false);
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

TvActivationAdaptor::TvActivationAdaptor(QObject *parent, Backend *backend, const QDBusConnection &bus)
    : QDBusAbstractAdaptor(parent), m_backend(backend),
      m_session(QRandomGenerator::global()->generate()) {
    m_editors.setWatchMode(QDBusServiceWatcher::WatchForUnregistration);
    m_editors.setConnection(bus);
    connect(&m_editors, &QDBusServiceWatcher::serviceUnregistered, this, &TvActivationAdaptor::forgetEditor);
    if (backend) {
        connect(backend, &Backend::searchActiveChanged, this, &TvActivationAdaptor::resetSearch);
        connect(backend, &Backend::playingChanged, this, &TvActivationAdaptor::resetSearch);
        connect(backend, &Backend::tvModeChanged, this, &TvActivationAdaptor::resetSearch);
    }
    resetSearch();
}

QString MprisRootAdaptor::identity() const {
    auto *control = qobject_cast<MediaControl *>(parent());
    return control && control->m_backend && control->m_backend->youtubeMode()
        ? QStringLiteral("YouTube") : QStringLiteral("StreamHub");
}

QString MprisRootAdaptor::desktopEntry() const {
    return identity() == "YouTube" ? QStringLiteral("org.omarchy.streamhub-youtube") : QStringLiteral("streamhub");
}

void TvActivationAdaptor::ActivateTV(bool youtube, bool resume) {
    if (m_backend) m_backend->setTvMode(true);
    ActivateApp(youtube, resume);
}

void TvActivationAdaptor::ActivateApp(bool youtube, bool resume) {
    if (m_backend) m_backend->setYoutubeMode(youtube);
    Activate(resume);
}

void TvActivationAdaptor::Activate(bool resume) {
    if (auto *control = qobject_cast<MediaControl *>(parent()))
        emit control->activateRequested(resume);
}

uint TvActivationAdaptor::playbackControls() const {
    return m_backend ? m_backend->playbackControls() : 0;
}

uint TvActivationAdaptor::searchSession() const {
    return m_backend && m_backend->tvMode() && m_backend->searchActive() && !m_backend->playing()
        ? m_session : 0;
}

void TvActivationAdaptor::resetSearch() {
    // Invalidate late replies, including a close followed immediately by reopen.
    if (++m_session == 0) ++m_session;
    if (!m_editors.watchedServices().isEmpty()) {
        m_editors.setWatchedServices({});
        if (m_backend) emit m_backend->remoteEditing(false);
    }
}

void TvActivationAdaptor::forgetEditor(const QString &sender) {
    if (m_editors.removeWatchedService(sender) && m_editors.watchedServices().isEmpty() && m_backend)
        emit m_backend->remoteEditing(false);
}

bool TvActivationAdaptor::RemoteEditing(uint session, bool active, const QDBusMessage &request) {
    const auto sender = request.service();
    if (!session || session != searchSession() || sender.isEmpty()) return false;
    if (!active) {
        forgetEditor(sender);
    } else if (!m_editors.watchedServices().contains(sender)) {
        const bool first = m_editors.watchedServices().isEmpty();
        m_editors.addWatchedService(sender);
        if (first) emit m_backend->remoteEditing(true);
    }
    return true;
}

bool TvActivationAdaptor::SearchText(uint session, const QString &value, bool submit, const QDBusMessage &request) {
    static const QRegularExpression control(R"([\x00-\x1f\x7f-\x9f\x{2028}\x{2029}])");
    const auto sender = request.service();
    if (!session || session != searchSession() || !m_editors.watchedServices().contains(sender)
        || value.isEmpty() || value.size() > 192 || !value.isValidUtf16()
        || value.contains(control) || (submit && value.trimmed().isEmpty()))
        return false;
    // Never export a draft as a D-Bus property or signal. Consume only the
    // editor that sent it, leaving a second connected remote unaffected.
    emit m_backend->remoteSearchText(value, submit);
    forgetEditor(sender);
    return true;
}

MprisRootAdaptor::MprisRootAdaptor(MediaControl *parent) : QDBusAbstractAdaptor(parent) {}

void MprisRootAdaptor::Raise() {
    emit static_cast<MediaControl *>(parent())->activateRequested(false);
}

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
    meta.insert("mpris:trackid", QVariant::fromValue(QDBusObjectPath(QStringLiteral("/org/mpris/MediaPlayer2/Track/%1").arg(m_control->m_backend->selectedAt()))));
    meta.insert("xesam:title", m_control->m_backend->currentTitle());
    if (!m_control->m_backend->currentChannel().isEmpty())
        meta.insert("xesam:artist", QStringList{m_control->m_backend->currentChannel()});
    if (m_control->m_durationSec > 0.0)
        meta.insert("mpris:length", static_cast<qlonglong>(m_control->m_durationSec * 1000000.0));
    return meta;
}

bool MprisPlayerAdaptor::canPlay() const {
    return m_control && m_control->m_backend && (m_control->m_backend->playbackControls() & 1);
}

bool MprisPlayerAdaptor::canPause() const { return canPlay(); }

bool MprisPlayerAdaptor::canSeek() const {
    return canPlay() && m_control->m_backend->player()->seekable();
}

bool MprisPlayerAdaptor::canGoNext() const {
    return canPlay() && (m_control->m_backend->playbackControls() & 16);
}

bool MprisPlayerAdaptor::canGoPrevious() const {
    return canPlay() && (m_control->m_backend->playbackControls() & 8);
}

double MprisPlayerAdaptor::rate() const {
    return canPlay() ? m_control->m_backend->player()->speed() : 1.0;
}

void MprisPlayerAdaptor::setRate(double value) {
    if (canPlay() && std::isfinite(value))
        m_control->m_backend->player()->setSpeed(qBound(minimumRate(), value, maximumRate()));
}

double MprisPlayerAdaptor::volume() const {
    return canPlay() ? m_control->m_backend->player()->volume() / 100.0 : 1.0;
}

void MprisPlayerAdaptor::setVolume(double value) {
    if (canPlay() && std::isfinite(value))
        m_control->m_backend->player()->setVolume(qRound(qBound(0.0, value, 1.0) * 100));
}

qlonglong MprisPlayerAdaptor::position() const {
    return canPlay() ? qRound64(m_control->m_backend->player()->position() * 1000000.0) : 0;
}

void MprisPlayerAdaptor::SetPosition(const QDBusObjectPath &trackId, qlonglong positionUsec) {
    if (!canSeek() || positionUsec < 0 || positionUsec > m_control->m_durationSec * 1000000.0
        || trackId != metadata().value("mpris:trackid").value<QDBusObjectPath>()) return;
    m_control->m_backend->player()->seekAbsolute(positionUsec / 1000000.0);
}

void MprisPlayerAdaptor::Next() {
    if (canGoNext()) emit m_control->nextRequested();
}

void MprisPlayerAdaptor::Previous() {
    if (canGoPrevious()) emit m_control->previousRequested();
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
    if (canSeek())
        emit m_control->seekRequested(static_cast<double>(offsetUsec) / 1000000.0);
}
