#pragma once

#include <QDBusAbstractAdaptor>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusServiceWatcher>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantMap>

class Backend;
class MprisPlayerAdaptor;

class MediaControl : public QObject {
    Q_OBJECT

public:
    explicit MediaControl(Backend *backend, QObject *parent = nullptr);
    ~MediaControl() override;

    bool registered() const { return m_registered; }
    void updateInhibit(bool active);
    void setPlaybackState(bool playing, bool paused, double durationSec = 0.0);

signals:
    void activateRequested(bool resume);
    void playPauseRequested();
    void stopRequested();
    void nextRequested();
    void previousRequested();
    void seekRequested(double deltaSeconds);

private:
    void publishState();
    void emitMprisPropertiesChanged(const QVariantMap &changed);

    QPointer<Backend> m_backend;
    MprisPlayerAdaptor *m_playerAdaptor = nullptr;
    bool m_registered = false;
    bool m_playing = false;
    bool m_paused = false;
    double m_durationSec = 0.0;
    quint32 m_inhibitCookie = 0;
    bool m_inhibited = false;
    bool m_inhibitPending = false;
    bool m_inhibitRequested = false;
    QString m_lastStatus = QStringLiteral("Stopped");
    QVariantMap m_lastMetadata;
    QVariantMap m_lastCapabilities;

    friend class MprisRootAdaptor;
    friend class MprisPlayerAdaptor;
};

class TvActivationAdaptor : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.omarchy.StreamHub")
    Q_PROPERTY(uint SearchSession READ searchSession)
    Q_PROPERTY(uint PlaybackControls READ playbackControls)
public:
    TvActivationAdaptor(QObject *parent, Backend *backend, const QDBusConnection &bus);
    uint searchSession() const;
    uint playbackControls() const;
public slots:
    void Activate(bool resume);
    void ActivateApp(bool youtube, bool resume);
    void ActivateTV(bool youtube, bool resume);
    bool RemoteEditing(uint session, bool active, const QDBusMessage &request);
    bool SearchText(uint session, const QString &value, bool submit, const QDBusMessage &request);
private:
    void resetSearch();
    void forgetEditor(const QString &sender);
    QPointer<Backend> m_backend;
    QDBusServiceWatcher m_editors;
    uint m_session;
};

class MprisRootAdaptor : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2")
    Q_PROPERTY(bool CanQuit READ canQuit CONSTANT)
    Q_PROPERTY(bool CanRaise READ canRaise CONSTANT)
    Q_PROPERTY(bool HasTrackList READ hasTrackList CONSTANT)
    Q_PROPERTY(QString Identity READ identity)
    Q_PROPERTY(QString DesktopEntry READ desktopEntry)
    Q_PROPERTY(QStringList SupportedUriSchemes READ supportedUriSchemes CONSTANT)
    Q_PROPERTY(QStringList SupportedMimeTypes READ supportedMimeTypes CONSTANT)

public:
    explicit MprisRootAdaptor(MediaControl *parent);

    bool canQuit() const { return true; }
    bool canRaise() const { return true; }
    bool hasTrackList() const { return false; }
    QString identity() const;
    QString desktopEntry() const;
    QStringList supportedUriSchemes() const { return {"http", "https"}; }
    QStringList supportedMimeTypes() const { return {"video/mp4", "video/webm"}; }

public slots:
    void Quit();
    void Raise();
};

class MprisPlayerAdaptor : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2.Player")
    Q_PROPERTY(QString PlaybackStatus READ playbackStatus)
    Q_PROPERTY(double Rate READ rate WRITE setRate)
    Q_PROPERTY(QVariantMap Metadata READ metadata)
    Q_PROPERTY(double Volume READ volume WRITE setVolume)
    Q_PROPERTY(qlonglong Position READ position)
    Q_PROPERTY(double MinimumRate READ minimumRate CONSTANT)
    Q_PROPERTY(double MaximumRate READ maximumRate CONSTANT)
    Q_PROPERTY(bool CanGoNext READ canGoNext)
    Q_PROPERTY(bool CanGoPrevious READ canGoPrevious)
    Q_PROPERTY(bool CanPlay READ canPlay)
    Q_PROPERTY(bool CanPause READ canPause)
    Q_PROPERTY(bool CanSeek READ canSeek)
    Q_PROPERTY(bool CanControl READ canControl CONSTANT)

public:
    explicit MprisPlayerAdaptor(MediaControl *parent);

    QString playbackStatus() const;
    double rate() const;
    void setRate(double);
    QVariantMap metadata() const;
    double volume() const;
    void setVolume(double);
    qlonglong position() const;
    double minimumRate() const { return 0.5; }
    double maximumRate() const { return 2.0; }
    bool canGoNext() const;
    bool canGoPrevious() const;
    bool canPlay() const;
    bool canPause() const;
    bool canSeek() const;
    bool canControl() const { return true; }

public slots:
    void Next();
    void Previous();
    void Pause();
    void PlayPause();
    void Stop();
    void Play();
    void Seek(qlonglong offsetUsec);
    void SetPosition(const QDBusObjectPath &trackId, qlonglong positionUsec);

private:
    MediaControl *m_control = nullptr;
};
