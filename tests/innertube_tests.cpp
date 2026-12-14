// Offline parser regressions. Fixtures are synthetic, with no cookies, tokens or live URLs.
#include "innertube.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

namespace {
const QUrl base("https://media.invalid/root/master.m3u8");

QJsonObject video(QString path, int height, int fps, int bitrate, QString codec = "avc1") {
    return {{"url", base.resolved(QUrl(path)).toString()}, {"height", height}, {"fps", fps},
            {"bitrate", bitrate}, {"mimeType", "video/mp4; codecs=\"" + codec + "\""}};
}

QByteArray player(QJsonArray tracks, QJsonArray adaptive = {}, QString manifest = {}) {
    const QJsonObject data{{"formats", tracks}, {"adaptiveFormats", adaptive}, {"hlsManifestUrl", manifest}};
    const QJsonObject status{{"status", "OK"}};
    return QJsonDocument(QJsonObject{{"playabilityStatus", status}, {"streamingData", data}})
        .toJson(QJsonDocument::Compact);
}
}

class InnerTubeTests : public QObject {
    Q_OBJECT
private slots:
    void payloadsLeaveRegionAndContentChecksToYouTube() {
        for (const auto &payload : {InnerTube::buildPlayerPayload("abcdefghij1"),
                                    InnerTube::buildSearchPayload("sample"),
                                    InnerTube::buildBrowsePayload("FEsubscriptions")}) {
            const auto root = QJsonDocument::fromJson(payload).object();
            const auto client = root.value("context").toObject().value("client").toObject();
            QVERIFY(!client.value("clientName").toString().isEmpty());
            QVERIFY(!client.contains("gl"));
            QVERIFY(!root.contains("contentCheckOk"));
            QVERIFY(!root.contains("racyCheckOk"));
        }
    }

    void autoAvoidsDoubleRateAvcAtTheSameQuality() {
        const auto standard = video("standard", 720, 30, 1300000);
        const auto high = video("high", 720, 60, 2000000);
        for (const auto &tracks : {QJsonArray{standard, high}, QJsonArray{high, standard}}) {
            QCOMPARE(InnerTube::parsePlayerJson(player(tracks), 720, true).videoUrl, "https://media.invalid/root/standard");
            QCOMPARE(InnerTube::parsePlayerJson(player(tracks), 720).videoUrl, "https://media.invalid/root/high");
        }
        const QByteArray master = "#EXTM3U\n"
            "#EXT-X-STREAM-INF:RESOLUTION=1280x720,BANDWIDTH=900000,FRAME-RATE=29.97,CODECS=\"avc1.4d401f\"\nstandard\n"
            "#EXT-X-STREAM-INF:RESOLUTION=1280x720,BANDWIDTH=1400000,FRAME-RATE=59.94,CODECS=\"avc1.4d401f\"\nhigh\n";
        QCOMPARE(InnerTube::parseHlsManifest(master, 720, {}, base, true).videoUrl, "https://media.invalid/root/standard");
        QCOMPARE(InnerTube::parseHlsManifest(master, 720, {}, base).videoUrl, "https://media.invalid/root/high");
    }

    void portraitResolutionUsesShortSide() {
        auto vertical = video("vertical", 1280, 30, 1300000);
        vertical["width"] = 720;
        const auto stream = InnerTube::parsePlayerJson(player({vertical}), 720, true);
        QCOMPARE(stream.selectedHeight, 720);
        QCOMPARE(stream.availableHeights, QList<int>{720});
        const QByteArray master = "#EXTM3U\n"
            "#EXT-X-STREAM-INF:RESOLUTION=720x1280,BANDWIDTH=1300000\nvertical\n"
            "#EXT-X-STREAM-INF:RESOLUTION=480x854,BANDWIDTH=900000\nsmall\n";
        const auto hls = InnerTube::parseHlsManifest(master, 720, {}, base, true);
        QCOMPARE(hls.selectedHeight, 720);
        QCOMPARE(hls.availableHeights, QList<int>({720, 480}));
    }

    void hlsUsesPeakBandwidthAndKeepsMatchingAudio() {
        const QByteArray master = "#EXTM3U\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",DEFAULT=YES,URI=\"../a?x=%7e%2f,a+b\"\n"
            "#EXT-X-STREAM-INF:AVERAGE-BANDWIDTH=800000,BANDWIDTH=2200000,RESOLUTION=1280x720,AUDIO=\"a\"\n"
            "hi?x=%7e%2f,a+b\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=1100000,RESOLUTION=1280x720\nstandard\n";
        const auto stream = InnerTube::parseHlsManifest(master, 720, {}, base);
        QCOMPARE(stream.videoUrl, "https://media.invalid/root/hi?x=%7e%2f,a+b");
        QCOMPARE(stream.audioUrl, "https://media.invalid/a?x=%7e%2f,a+b");
    }

    void hlsFallbackStillPrefersAvc() {
        const QByteArray master = "#EXTM3U\n"
            "#EXT-X-STREAM-INF:RESOLUTION=1280x720,BANDWIDTH=1300000,CODECS=\"av01.0.05M.08\"\nheavy\n"
            "#EXT-X-STREAM-INF:RESOLUTION=1280x720,BANDWIDTH=900000,CODECS=\"avc1.4d401f\"\navc\n";
        QCOMPARE(InnerTube::parseHlsManifest(master, 480, {}, base, true).videoUrl, "https://media.invalid/root/avc");
    }

    void hlsFallbackNeverForcesHighResolution() {
        const QByteArray heavy = "#EXTM3U\n"
            "#EXT-X-STREAM-INF:RESOLUTION=3840x2160,BANDWIDTH=15000000,CODECS=\"av01.0.05M.08\"\n4k\n";
        const QByteArray hd = heavy + "#EXT-X-STREAM-INF:RESOLUTION=1920x1080,BANDWIDTH=4000000\n1080\n";
        const QByteArray both = hd + "#EXT-X-STREAM-INF:RESOLUTION=1280x720,BANDWIDTH=1300000\n720\n";
        QVERIFY(!InnerTube::parseHlsManifest(heavy, 720, {}, base, true).ok());
        QVERIFY(!InnerTube::parseHlsManifest(heavy, 1080, {}, base).ok());
        QVERIFY(!InnerTube::parseHlsManifest(hd, 720, {}, base, true).ok());
        QCOMPARE(InnerTube::parseHlsManifest(hd, 1080, {}, base).selectedHeight, 1080);
        const auto stream = InnerTube::parseHlsManifest(both, 720, {}, base, true);
        QCOMPARE(stream.selectedHeight, 720);
        QCOMPARE(stream.availableHeights, QList<int>({1080, 720}));
    }

    void unusableAudioDoesNotProduceSilentPlayback() {
        const auto picture = video("picture", 720, 30, 1300000);
        const auto muxed = video("muxed", 360, 30, 500000);
        const QJsonObject audio{{"mimeType", "audio/mp4"}, {"url", "https://media.invalid/audio"}};
        QVERIFY(InnerTube::parsePlayerJson(player({}, {picture}), 720).ok());
        auto protectedAudio = audio;
        protectedAudio["drmFamilies"] = QJsonArray{"WIDEVINE"};
        auto cipher = audio;
        cipher.remove("url");
        cipher["signatureCipher"] = "opaque";
        auto insecure = audio;
        insecure["url"] = "http://media.invalid/audio";
        for (const auto &unusable : {protectedAudio, cipher, insecure}) {
            const QJsonArray tracks{picture, unusable};
            const auto failed = InnerTube::parsePlayerJson(player({}, tracks), 720);
            QVERIFY(!failed.ok());
            QVERIFY(!failed.error.isEmpty());
            QVERIFY(failed.availableHeights.isEmpty());
            const auto fallback = InnerTube::parsePlayerJson(player({muxed}, tracks), 720);
            QCOMPARE(fallback.selectedHeight, 360);
            QCOMPARE(fallback.availableHeights, QList<int>{360});
            const auto hls = InnerTube::parsePlayerJson(player({}, tracks, base.toString()), 720);
            QCOMPARE(hls.hlsUrl, base.toString());
            QVERIFY(hls.videoUrl.isEmpty());
            const auto usable = InnerTube::parsePlayerJson(player({}, {picture, unusable, audio}), 720);
            QCOMPARE(usable.selectedHeight, 720);
            QCOMPARE(usable.audioUrl, audio.value("url").toString());
        }
    }

    void unavailableAndProtectedTracksStayUnavailable() {
        const auto response = InnerTube::parsePlayerJson(
            "{\"playabilityStatus\":{\"status\":\"LOGIN_REQUIRED\",\"reason\":\"Sign in\"},"
            "\"streamingData\":{\"formats\":[{\"height\":360,\"url\":\"https://media.invalid/restricted\"}]}}", 720);
        QVERIFY(!response.ok());
        QCOMPARE(response.error, "Sign in");
        auto protectedVideo = video("protected", 720, 30, 1500000);
        protectedVideo["drmFamilies"] = QJsonArray{"WIDEVINE"};
        QVERIFY(!InnerTube::parsePlayerJson(player({protectedVideo}), 720).ok());
        auto cipherOnly = video("cipher", 720, 30, 1500000);
        cipherOnly.remove("url");
        cipherOnly["signatureCipher"] = "opaque";
        QVERIFY(!InnerTube::parsePlayerJson(player({cipherOnly}), 720).ok());
    }

    void durationsDoNotInventLiveStreams() {
        const auto results = InnerTube::parseBrowseJson(
            "{\"items\":["
            "{\"videoRenderer\":{\"videoId\":\"abcdefghij1\"}},"
            "{\"videoRenderer\":{\"videoId\":\"abcdefghij2\",\"thumbnailOverlays\":["
            "{\"thumbnailOverlayTimeStatusRenderer\":{\"text\":{\"simpleText\":\"12:34\"}}}]}},"
            "{\"videoRenderer\":{\"videoId\":\"abcdefghij3\",\"badges\":["
            "{\"metadataBadgeRenderer\":{\"style\":\"BADGE_STYLE_TYPE_LIVE_NOW\"}}]}},"
            "{\"lockupViewModel\":{\"contentId\":\"abcdefghij4\"}}]}");
        QCOMPARE(results.size(), 4);
        QVERIFY(results[0].toMap().value("duration").toString().isEmpty());
        QCOMPARE(results[1].toMap().value("duration").toString(), "12:34");
        QCOMPARE(results[2].toMap().value("duration").toString(), "LIVE");
        QVERIFY(results[3].toMap().value("duration").toString().isEmpty());
    }
};

QTEST_APPLESS_MAIN(InnerTubeTests)
#include "innertube_tests.moc"
