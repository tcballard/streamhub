#pragma once

#include <QQuickFramebufferObject>
#include <QString>
#include <memory>
#include <ctime>
#include <QHash>
#include <mpv/client.h>

class MpvRenderer;
struct MpvSharedState;

class MpvItem : public QQuickFramebufferObject {
    Q_OBJECT
    Q_PROPERTY(bool loaded READ loaded NOTIFY loadedChanged)
    Q_PROPERTY(bool seekable READ seekable NOTIFY seekableChanged)
    Q_PROPERTY(bool captionInset READ captionInset WRITE setCaptionInset)
    Q_PROPERTY(bool captionsAvailable READ captionsAvailable NOTIFY captionsAvailableChanged)
    Q_PROPERTY(bool paused READ paused NOTIFY pausedChanged)
    Q_PROPERTY(bool buffering READ buffering NOTIFY bufferingChanged)
    Q_PROPERTY(double position READ position NOTIFY positionChanged)
    Q_PROPERTY(double duration READ duration NOTIFY durationChanged)
    Q_PROPERTY(int volume READ volume NOTIFY volumeChanged)
    Q_PROPERTY(double speed READ speed NOTIFY speedChanged)
    Q_PROPERTY(bool subtitlesEnabled READ subtitlesEnabled NOTIFY subtitlesEnabledChanged)
    Q_PROPERTY(QString mediaTitle READ mediaTitle NOTIFY mediaTitleChanged)

public:
    explicit MpvItem(QQuickItem *parent = nullptr);
    ~MpvItem() override;

    Renderer *createRenderer() const override;

    bool loaded() const;
    bool seekable() const { return m_seekable; }
    bool captionInset() const { return m_captionInset; }
    void setCaptionInset(bool value);
    bool captionsAvailable() const { return !m_pendingSubtitleUrl.isEmpty(); }
    bool paused() const { return m_paused; }
    bool buffering() const { return m_opening || m_pausedForCache; }
    double position() const { return m_position; }
    double duration() const { return m_duration; }
    int volume() const { return m_volume; }
    double speed() const { return m_speed; }
    bool subtitlesEnabled() const { return m_subtitlesEnabled; }
    QString mediaTitle() const { return m_mediaTitle; }

    mpv_handle *mpvHandle() const { return m_mpv; }

    Q_INVOKABLE QString sampleStats();
    Q_INVOKABLE void loadUrl(const QString &url);
    Q_INVOKABLE void loadDirectStream(const QString &videoUrl, const QString &audioUrl = {},
                                      const QString &subtitleUrl = {}, qint64 selectedAt = 0, int height = 0);
    Q_INVOKABLE void toggleSubtitles();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void togglePause();
    Q_INVOKABLE void seekRelative(double seconds);
    Q_INVOKABLE void seekAbsolute(double seconds);
    Q_INVOKABLE void setVolume(int vol);
    Q_INVOKABLE void setSpeed(double rate);

signals:
    void loadedChanged();
    void seekableChanged();
    void captionsAvailableChanged();
    void captionsUnavailable();
    void audioUnavailable();
    void sourceFailed();
    void pausedChanged();
    void bufferingChanged();
    void positionChanged();
    void durationChanged();
    void volumeChanged();
    void speedChanged();
    void subtitlesEnabledChanged();
    void mediaTitleChanged();
    void playbackError(const QString &message, bool failedToOpen = false, bool allowRefresh = true);
    void playbackEnded();
    void mpvEventsReady();

private slots:
    void onMpvEvents();

private:
    friend class MpvRenderer;
    static void onWakeup(void *ctx);
    void startPendingVideo();
    QString m_pendingVideo;

    std::shared_ptr<MpvSharedState> m_state;
    mpv_handle *m_mpv = nullptr;
    enum class FileState { Stopped, AwaitingReply, AwaitingStart, Active, OpenFailed };
    FileState m_fileState = FileState::Stopped;
    qint64 m_entryId = 0;
    quint64 m_fileGeneration = 1;
    int m_refusalStatus = 0;
    bool m_expectAudio = false;
    void reportOpenFailure(quint64 generation);
    quint64 m_statsRequest = 1;
    qint64 m_propertiesMs = -1;
    QHash<QString, QString> m_metrics;
    qint64 m_lastMs = 0;
    std::clock_t m_lastCpu = 0;
    void setLoaded(bool value);
    void setBuffering(bool opening, bool pausedForCache);
    void reportPlaybackEvent(const char *event) const;
    bool m_seekable = false;
    bool m_adaptFrameTiming = false;
    bool m_checkFrameTiming = false;
    bool m_paused = false;
    bool m_opening = false;
    bool m_pausedForCache = false;
    double m_position = 0.0;
    double m_duration = 0.0;
    int m_volume = 100;
    double m_speed = 1.0;
    bool m_subtitlesEnabled = false;
    QString m_mediaTitle;
    QString m_pendingSubtitleUrl;
    void rejectSubtitles();
    bool m_captionInset = false;
    bool m_subtitleAdded = false;
};
