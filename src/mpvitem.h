#pragma once

#include <QQuickFramebufferObject>
#include <QString>
#include <memory>
#include <mpv/client.h>

class MpvRenderer;
struct MpvSharedState;

class MpvItem : public QQuickFramebufferObject {
    Q_OBJECT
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

    bool paused() const { return m_paused; }
    bool buffering() const { return m_buffering; }
    double position() const { return m_position; }
    double duration() const { return m_duration; }
    int volume() const { return m_volume; }
    double speed() const { return m_speed; }
    bool subtitlesEnabled() const { return m_subtitlesEnabled; }
    QString mediaTitle() const { return m_mediaTitle; }

    mpv_handle *mpvHandle() const { return m_mpv; }

    Q_INVOKABLE void loadUrl(const QString &url);
    Q_INVOKABLE void loadDirectStream(const QString &videoUrl, const QString &audioUrl = {},
                                      const QString &subtitleUrl = {});
    Q_INVOKABLE void toggleSubtitles();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void togglePause();
    Q_INVOKABLE void seekRelative(double seconds);
    Q_INVOKABLE void seekAbsolute(double seconds);
    Q_INVOKABLE void setVolume(int vol);
    Q_INVOKABLE void setSpeed(double rate);

signals:
    void pausedChanged();
    void bufferingChanged();
    void positionChanged();
    void durationChanged();
    void volumeChanged();
    void speedChanged();
    void subtitlesEnabledChanged();
    void mediaTitleChanged();
    void playbackError(const QString &message);
    void playbackEnded();
    void mpvEventsReady();

private slots:
    void onMpvEvents();

private:
    static void onWakeup(void *ctx);

    std::shared_ptr<MpvSharedState> m_state;
    mpv_handle *m_mpv = nullptr;
    bool m_paused = false;
    bool m_buffering = false;
    double m_position = 0.0;
    double m_duration = 0.0;
    int m_volume = 100;
    double m_speed = 1.0;
    bool m_subtitlesEnabled = false;
    QString m_mediaTitle;
    QString m_pendingSubtitleUrl;
    bool m_subtitleAdded = false;
};
