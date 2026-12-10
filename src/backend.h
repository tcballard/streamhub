#pragma once

#include <QObject>
#include <QProcess>
#include <QString>
#include <QVariantList>

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList results READ results NOTIFY resultsChanged)
    Q_PROPERTY(QString activeCategory READ activeCategory NOTIFY activeCategoryChanged)
    Q_PROPERTY(bool searching READ searching NOTIFY searchingChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(QString currentUrl READ currentUrl NOTIFY currentVideoChanged)
    Q_PROPERTY(QString currentTitle READ currentTitle NOTIFY currentVideoChanged)
    Q_PROPERTY(QString currentChannel READ currentChannel NOTIFY currentVideoChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)
    Q_PROPERTY(QString hwLabel READ hwLabel CONSTANT)
    Q_PROPERTY(bool siriRemoteConnected READ siriRemoteConnected NOTIFY siriRemoteChanged)

public:
    explicit Backend(QObject *parent = nullptr);
    ~Backend() override;

    QVariantList results() const { return m_results; }
    QString activeCategory() const { return m_activeCategory; }
    bool searching() const { return m_searching; }
    bool playing() const { return m_playing; }
    QString currentUrl() const { return m_currentUrl; }
    QString currentTitle() const { return m_currentTitle; }
    QString currentChannel() const { return m_currentChannel; }
    QString statusMessage() const { return m_statusMessage; }
    QString hwLabel() const { return m_hwLabel; }
    bool siriRemoteConnected() const { return m_siriRemoteConnected; }

    Q_INVOKABLE void searchYouTube(const QString &query);
    Q_INVOKABLE void loadCategory(const QString &category);
    Q_INVOKABLE void playVideo(const QString &url, const QString &title, const QString &channel = {});
    Q_INVOKABLE void stopPlayback();
    Q_INVOKABLE void clearResults();
    Q_INVOKABLE void launchNetflix();
    Q_INVOKABLE void launchYouTubeWeb();
    Q_INVOKABLE QString formatTime(double seconds) const;

    // Test helper: parse raw yt-dlp JSON output directly without spawning yt-dlp.
    bool parseSearchJson(const QByteArray &json, const QString &query);

signals:
    void resultsChanged();
    void activeCategoryChanged();
    void searchingChanged();
    void playingChanged();
    void currentVideoChanged();
    void statusMessageChanged();
    void siriRemoteChanged();

private:
    void setStatus(const QString &msg);
    void launchWebApp(const QString &id, const QString &url);
    bool detectSiriRemote() const;

    QProcess *m_searchProc = nullptr;
    QString m_pendingQuery;
    QString m_activeCategory;
    QVariantList m_results;
    bool m_searching = false;
    bool m_playing = false;
    QString m_currentUrl;
    QString m_currentTitle;
    QString m_currentChannel;
    QString m_statusMessage;
    QString m_hwLabel;
    bool m_siriRemoteConnected = false;
};
