#pragma once

#include "cookiereader.h"
#include "providerapps.h"
#include "mpvitem.h"
#include <QPointer>
#include "../wpe/session.h"

#include <QDeadlineTimer>
#include <QHash>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>

struct ResolvedStream;

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList results READ results NOTIFY resultsChanged)
    Q_PROPERTY(QVariantList history READ history NOTIFY historyChanged)
    Q_PROPERTY(QVariantList services READ services NOTIFY servicesChanged)
    Q_PROPERTY(QVariantList allServices READ allServices NOTIFY servicesChanged)
    Q_PROPERTY(QStringList providerApps READ providerApps NOTIFY providerAppsChanged)
    Q_PROPERTY(QString providerError READ providerError NOTIFY providerErrorChanged)
    Q_PROPERTY(QString activeCategory READ activeCategory NOTIFY activeCategoryChanged)
    Q_PROPERTY(QString cookieBrowser READ cookieBrowser WRITE setCookieBrowser NOTIFY cookieBrowserChanged)
    Q_PROPERTY(QString activeServiceId READ activeServiceId NOTIFY activeServiceChanged)
    Q_PROPERTY(QString activeServiceName READ activeServiceName NOTIFY activeServiceChanged)
    Q_PROPERTY(QString activeWebUrl READ activeWebUrl NOTIFY activeServiceChanged)
    Q_PROPERTY(bool webEngineAvailable READ webEngineAvailable CONSTANT)
    Q_PROPERTY(bool searching READ searching NOTIFY searchingChanged)
    Q_PROPERTY(bool searchActive READ searchActive WRITE setSearchActive NOTIFY searchActiveChanged)
    Q_PROPERTY(bool searchRetryable READ searchRetryable NOTIFY searchingChanged)
    Q_PROPERTY(QString searchError READ searchError NOTIFY searchingChanged)
    Q_PROPERTY(QString submittedQuery READ submittedQuery NOTIFY searchingChanged)
    Q_PROPERTY(qint64 selectedAt READ selectedAt NOTIFY currentVideoChanged)
    Q_PROPERTY(bool benchmarkMode READ benchmarkMode CONSTANT)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(QString currentUrl READ currentUrl NOTIFY currentVideoChanged)
    Q_PROPERTY(bool youtubeVideo READ youtubeVideo NOTIFY currentVideoChanged)
    Q_PROPERTY(bool watchInBrowser READ watchInBrowser NOTIFY tvModeChanged)
    Q_PROPERTY(QString currentVideoStreamUrl READ currentVideoStreamUrl NOTIFY streamReady)
    Q_PROPERTY(QString currentAudioStreamUrl READ currentAudioStreamUrl NOTIFY streamReady)
    Q_PROPERTY(QString currentCaptionUrl READ currentCaptionUrl NOTIFY streamReady)
    Q_PROPERTY(int currentQuality READ currentQuality NOTIFY streamReady)
    Q_PROPERTY(QVariantList availableQualities READ availableQualities NOTIFY streamReady)
    Q_PROPERTY(int preferredQuality READ preferredQuality WRITE setPreferredQuality NOTIFY preferredQualityChanged)
    Q_PROPERTY(bool sponsorBlockEnabled READ sponsorBlockEnabled WRITE setSponsorBlockEnabled NOTIFY sponsorBlockChanged)
    Q_PROPERTY(QVariantList sponsorSegments READ sponsorSegments NOTIFY sponsorSegmentsChanged)
    Q_PROPERTY(QString currentTitle READ currentTitle NOTIFY currentVideoChanged)
    Q_PROPERTY(QString currentChannel READ currentChannel NOTIFY currentVideoChanged)
    Q_PROPERTY(double currentResumePosition READ currentResumePosition NOTIFY currentVideoChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)
    Q_PROPERTY(QString streamError READ streamError NOTIFY streamErrorChanged)
    Q_PROPERTY(bool streamRefused READ streamRefused NOTIFY streamErrorChanged)
    Q_PROPERTY(bool resolvingStream READ resolvingStream NOTIFY resolvingStreamChanged)
    Q_PROPERTY(QString hwLabel READ hwLabel CONSTANT)
    Q_PROPERTY(QString deviceModel READ deviceModel CONSTANT)
    Q_PROPERTY(QString formFactor READ formFactor CONSTANT)
    Q_PROPERTY(bool siriRemoteConnected READ siriRemoteConnected NOTIFY siriRemoteChanged)
    Q_PROPERTY(bool youtubeMode READ youtubeMode NOTIFY youtubeModeChanged)
    Q_PROPERTY(bool tvMode READ tvMode WRITE setTvMode NOTIFY tvModeChanged)
    Q_PROPERTY(QString makaseMode READ makaseMode NOTIFY makaseModeChanged)
    Q_PROPERTY(QVariantList audioSinks READ audioSinks NOTIFY audioSinksChanged)
    Q_PROPERTY(bool audioBusy READ audioBusy NOTIFY audioSinksChanged)
    Q_PROPERTY(QString audioError READ audioError NOTIFY audioSinksChanged)

public:
    explicit Backend(QObject *parent = nullptr, const QString &historyPath = {}, QNetworkAccessManager *network = nullptr,
                     bool youtube = false, bool manageOnly = false);
    ~Backend() override;

    QVariantList results() const { return m_results; }
    QVariantList history() const { return m_history; }
    QVariantList services() const { return m_services; }
    QVariantList allServices() const { return m_allServices; }
    QStringList providerApps() const { return m_providerApps; }
    QString providerError() const { return m_providerError; }
    bool servicesWritable() const { return m_servicesWritable; }
    bool importProvider(const QString &name, const QString &url, const QString &color, const QString &requestedId);
    QString activeCategory() const { return m_activeCategory; }
    QString cookieBrowser() const { return m_cookieBrowser; }
    QString activeServiceId() const { return m_activeServiceId; }
    QString activeServiceName() const { return m_activeServiceName; }
    QString activeWebUrl() const { return m_activeWebUrl; }
    bool webEngineAvailable() const { return m_webEngineAvailable; }
    bool searching() const { return m_searching; }
    bool searchActive() const { return m_searchActive; }
    void setSearchActive(bool active) {
        if (m_searchActive == active) return;
        m_searchActive = active;
        emit searchActiveChanged();
    }
    bool searchRetryable() const { return m_searchRetryable; }
    QString searchError() const { return m_searchError; }
    QString submittedQuery() const { return m_activeCategory.isEmpty() ? m_pendingQuery : QString{}; }
    qint64 selectedAt() const { return m_selectedAt; }
    bool benchmarkMode() const { return m_benchmark; }
    Q_INVOKABLE void attachPlayer(MpvItem *player);
    MpvItem *player() const { return m_player; }
    uint playbackControls() const;
    bool playing() const { return m_playing; }
    QString currentUrl() const { return m_currentUrl; }
    bool youtubeVideo() const;
    bool watchInBrowser() const;
    QString currentVideoStreamUrl() const { return m_currentVideoStreamUrl; }
    QString currentAudioStreamUrl() const { return m_currentAudioStreamUrl; }
    QString currentCaptionUrl() const { return m_currentCaptionUrl; }
    int currentQuality() const { return m_currentQuality; }
    QVariantList availableQualities() const { return m_availableQualities; }
    int preferredQuality() const { return m_preferredQuality; }
    bool sponsorBlockEnabled() const { return m_sponsorBlockEnabled; }
    QVariantList sponsorSegments() const { return m_sponsorSegments; }
    QString currentTitle() const { return m_currentTitle; }
    QString currentChannel() const { return m_currentChannel; }
    double currentResumePosition() const { return m_currentResumePosition; }
    QString statusMessage() const { return m_statusMessage; }
    QString streamError() const { return m_streamError; }
    bool streamRefused() const { return m_streamRefused; }
    bool resolvingStream() const { return m_resolvingStream; }
    QString hwLabel() const { return m_hwLabel; }
    QString deviceModel() const { return m_deviceModel; }
    QString formFactor() const { return m_formFactor; }
    static QString classifyFormFactor(const QString &deviceModel, int chassisType,
                                      const QString &makaseMode, bool siriRemote);
    bool siriRemoteConnected() const { return m_siriRemoteConnected; }
    bool youtubeMode() const { return m_youtubeMode; }
    void setYoutubeMode(bool youtube);
    bool tvMode() const { return m_tvMode; }
    QString makaseMode() const { return m_makaseMode; }
    QVariantList audioSinks() const { return m_audioSinks; }
    bool audioBusy() const { return m_audioBusy; }
    QString audioError() const { return m_audioError; }

    Q_INVOKABLE QString deleteLastCharacter(const QString &text) const;
    Q_INVOKABLE void retrySearch();
    Q_INVOKABLE void searchYouTube(const QString &query);
    Q_INVOKABLE void loadCategory(const QString &category);
    Q_INVOKABLE void setCookieBrowser(const QString &spec);
    Q_INVOKABLE void openService(const QString &id);
    Q_INVOKABLE void openYouTubeWeb();
    Q_INVOKABLE void closeWebService();
    void windowActivated() { m_wpe.parentActivated(); }
    void viewRaised();
    Q_INVOKABLE void toggleService(const QString &id);
    Q_INVOKABLE void refreshProviderApps();
    Q_INVOKABLE bool setProviderApp(const QString &id, bool enabled);
    Q_INVOKABLE bool addCustomService(const QString &name, const QString &url, const QString &color = {});
    Q_INVOKABLE void removeCustomService(const QString &id);
    Q_INVOKABLE void playVideo(const QString &url, const QString &title,
                               const QString &channel = {}, const QString &thumbnail = {},
                               double resumeAt = 0.0);
    bool resumeLatest();
    Q_INVOKABLE bool refreshFailedStart(bool allowRefresh = true);
    Q_INVOKABLE void retryCurrentVideo();
    Q_INVOKABLE void setPreferredQuality(int height, double currentPosition = 0.0);
    Q_INVOKABLE void setSponsorBlockEnabled(bool on);
    Q_INVOKABLE void launchBluetoothSettings();
    Q_INVOKABLE void recordProgress(double position, double duration);
    Q_INVOKABLE void notifyPlaybackState(bool playing, bool paused, double durationSec = 0.0);
    Q_INVOKABLE QVariantMap nextVideo() const;
    Q_INVOKABLE bool playNext();
    Q_INVOKABLE bool playPrevious();
    Q_INVOKABLE QString themedIcon(const QString &qrcPath, const QString &primaryHex,
                                   const QString &secondaryHex = {}) const;
    Q_INVOKABLE void stopPlayback();
    Q_INVOKABLE void clearResults();
    Q_INVOKABLE void launchNetflix();
    Q_INVOKABLE void launchYouTubeWeb();
    Q_INVOKABLE bool hasWebPlayer() const;
    Q_INVOKABLE void openWatchPage();
    Q_INVOKABLE void setTvMode(bool on);
    Q_INVOKABLE void refreshControlCenter();
    Q_INVOKABLE void setAudioSink(const QString &sinkName);
    Q_INVOKABLE void switchMakaseMode(const QString &mode);
    Q_INVOKABLE QString formatTime(double seconds) const;

    // Test helpers: parse raw yt-dlp JSON or YouTube HTML directly without network.
    bool parseSearchJson(const QByteArray &json, const QString &query);
    bool parseYouTubeHtml(const QByteArray &html, const QString &query);

signals:
    void resultsChanged();
    void historyChanged();
    void servicesChanged();
    void providerAppsChanged();
    void providerErrorChanged();
    void activeCategoryChanged();
    void cookieBrowserChanged();
    void activeServiceChanged();
    void webNotice(const QString &message);
    void searchingChanged();
    void searchActiveChanged();
    void remoteEditing(bool active);
    void remoteSearchText(const QString &value, bool submit);
    void playingChanged();
    void currentVideoChanged();
    void streamReady(const QString &videoUrl, const QString &audioUrl, const QString &captionUrl);
    void preferredQualityChanged();
    void sponsorBlockChanged();
    void sponsorSegmentsChanged();
    void statusMessageChanged();
    void streamErrorChanged();
    void playbackNotice(const QString &message);
    void resolvingStreamChanged();
    void siriRemoteChanged();
    void youtubeModeChanged();
    void tvModeChanged();
    void makaseModeChanged();
    void audioSinksChanged();
    void playbackProgress();
    void controlsChanged();
    void playbackStateReported(bool playing, bool paused, double durationSec);
    void mprisPlayPause();
    void mprisStop();
    void mprisSeek(double deltaSeconds);

private:
    void savePlayerProgress();
    void updatePlayerState();
    void updateCheckpointClock();
    QPointer<MpvItem> m_player;
    const bool m_benchmark = qEnvironmentVariableIsSet("STREAMHUB_BENCH_FILE");
    qint64 m_checkpointStarted = -1;
    qint64 m_remainingCheckpointMs = 5000;
    double m_previousPosition = 0;
    void setStatus(const QString &msg);
    void cancelSearch();
    void finishSearch(QNetworkReply *reply);
    void startFastSearch(const QString &query, const QString &cacheKey = {});
    void startBrowseFeed(const QString &browseId, const QString &label);
    void resolveCurrentVideoStream(const QString &url);
    void requestVisitorData();
    void fetchCurrentPlayer();
    void fetchHlsManifest(const QString &url, const QString &videoId,
                          const QString &hlsUrl, const QString &captionUrl);
    void applyResolvedPlayerJson(const QString &url, const QString &videoId, const QByteArray &json);
    void applyResolvedHls(const QString &videoId, bool cached);
    bool repeatsFailedStart(const ResolvedStream &stream) const;
    void acceptStream(ResolvedStream stream, bool cached);
    void failStream(const QString &error, bool refused = false);
    void rememberPlayer(const QString &id, const QByteArray &body, int expiresInSeconds);
    bool reusablePlayer(const QString &id);
    void forgetPlayer(const QString &id);
    void clearPlayerCache();
    QNetworkReply *requestPlayer(const QString &videoId);
    void setStreamError(const QString &err, bool refused = false);
    void setResolvingStream(bool resolving);
    void fetchSponsorSegments(const QString &videoId);
    const YouTubeAuth &ensureYouTubeAuth();
    enum class WebLaunch { Standard, Dedicated, WatchPage };
    void launchWebApp(const QString &id, const QString &url, WebLaunch mode = WebLaunch::Standard);
    bool detectSiriRemote() const;
    void loadHistory();
    void saveHistory();
    void loadServices();
    bool saveCustomService(const QString &name, const QString &url, const QString &color, const QString &requestedId, bool importing);
    QString servicesSource() const;
    bool saveServices();
    bool saveServicesLocked();
    bool saveServiceApp(const QVariantMap &service, bool enabled);
    void setProviderError(const QString &message);
    void loadFeedCache();
    void rememberFeed(const QString &category, const QVariantList &items);
    void saveFeedCache();
    void rebuildEnabledServices();

    QNetworkAccessManager *m_nam = nullptr;
    QNetworkReply *m_searchReply = nullptr;
    QNetworkReply *m_resolveReply = nullptr;
    QNetworkReply *m_hlsReply = nullptr;
    QNetworkReply *m_visitorReply = nullptr;
    qint64 m_selectedAt = 0;
    bool m_modePending = false;
    void queryAudioSinks(const QString &switchError = {});
    QObject m_audioProcesses;
    bool m_audioBusy = false;
    QString m_audioError;
    QNetworkReply *m_sponsorReply = nullptr;
    QString m_visitorData;
    bool m_waitingForVisitor = false;
    int m_visitorRefusal = 0;
    QTimer m_playerRetry;
    QString m_resumePath;
    QString m_historyPath;
    bool m_historyWritable = false;
    QByteArray m_historySnapshot;
    quint64 m_historyInode = 0;
    QString m_servicesPath;
    QString m_legacyServices;
    QVariantList m_defaultServices;
    QByteArray m_servicesSnapshot;
    bool m_servicesWritable = false;
    ProviderApps m_launchers;
    QStringList m_providerApps;
    QString m_providerError;
    QString m_feedCachePath;
    bool m_searchRetryable = false;
    QString m_searchError;
    QString m_pendingQuery;
    QString m_pendingCacheKey;
    QString m_activeCategory;
    QString m_cookieBrowser;
    bool m_cookieBrowserExplicit = false;
    bool m_authLoaded = false;
    YouTubeAuth m_youtubeAuth;
    int m_maxHeight = 1080;
    int m_previousQuality = -1; // Only while replacing an active stream.
    int m_preferredQuality = 0; // 0 = Auto (device maxHeight)
    bool m_sponsorBlockEnabled = false;
    struct PlayerResponse {
        QByteArray json;
        QDeadlineTimer deadline;
        qint64 validUntilUtc;
        void limitReuse(const ResolvedStream &stream);
    };
    QHash<QString, PlayerResponse> m_playerJsonCache;
    struct Manifest {
        QByteArray body;
        QUrl base;
        QString captions;
    };
    QHash<QString, Manifest> m_hlsCache;
    QStringList m_playerCacheOrder;
    QVariantList m_sponsorSegments;
    struct PublicFeed {
        QVariantList items;
        QDeadlineTimer freshUntil; // Disk snapshots start expired.
    };
    friend class OmarchyStreamingTests; // Exercise expiry without sleeping.
    QHash<QString, PublicFeed> m_feedCache;
    bool m_feedCacheDirty = false;
    QVariantList m_results;
    QVariantList m_history;
    QVariantList m_allServices;
    QVariantList m_services;
    QString m_activeServiceId = QStringLiteral("youtube");
    QString m_activeServiceName = QStringLiteral("YouTube");
    QString m_activeWebUrl;
    QString m_externalServiceId;
    WpeSession m_wpe;
    bool m_webEngineAvailable = false;
    bool m_youtubeMode = false;
    bool m_searching = false;
    bool m_searchActive = false;
    bool m_playing = false;
    QString m_currentUrl;
    QString m_currentVideoStreamUrl;
    QString m_currentAudioStreamUrl;
    QString m_currentCaptionUrl;
    int m_currentQuality = 0;
    QVariantList m_availableQualities;
    QString m_currentTitle;
    QString m_currentChannel;
    QString m_currentThumbnail;
    double m_currentResumePosition = 0.0;
    QString m_statusMessage;
    QString m_streamError;
    bool m_streamRefused = false;
    bool m_resolvingStream = false;
    bool m_canRetryStart = false;
    struct { QString video, audio; } m_failedStart;
    QString m_hwLabel;
    QString m_deviceModel;
    QString m_formFactor = QStringLiteral("desktop");
    bool m_siriRemoteConnected = false;
    bool m_tvMode = false;
    QString m_makaseMode;
    QVariantList m_audioSinks;
};
