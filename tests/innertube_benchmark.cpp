// Optional CPU microbenchmark. No network, QML, codecs or display are involved.
// c++ -O2 -std=c++17 -fPIC -Isrc tests/innertube_benchmark.cpp src/innertube.cpp $(pkg-config --cflags --libs Qt6Core) -o build/innertube_benchmark
// timeout 30 build/innertube_benchmark
#include "innertube.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>
#include <sys/resource.h>

int main() {
    // Model the cost of validating many long signed URLs using anonymous test data.
    const auto url = QString("https://media.example/live/track%1?variant=%2&x=") + QString(1100, 'z');
    QJsonArray tracks;
    for (const auto *codec : {"av01", "vp9", "avc1"}) {
        for (const int h : {2160, 1440, 1080, 720, 480, 360, 240, 144}) {
            for (const int fps : {60, 30}) {
                tracks.append(QJsonObject{
                    {"mimeType", QString("video/mp4; codecs=\"%1\"").arg(codec)},
                    {"height", h}, {"width", h * 16 / 9}, {"fps", fps},
                    {"bitrate", h * fps * 50}, {"url", url.arg(h).arg(fps)}});
            }
        }
    }
    tracks.append(QJsonObject{{"mimeType", "audio/mp4"}, {"bitrate", 128000}, {"url", url.arg(0).arg(0)}});
    const QByteArray body = QJsonDocument(QJsonObject{
        {"playabilityStatus", QJsonObject{{"status", "OK"}}},
        {"streamingData", QJsonObject{{"adaptiveFormats", tracks}}}}).toJson(QJsonDocument::Compact);

    constexpr int iterations = 2000;
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < iterations; ++i) {
        const auto stream = InnerTube::parsePlayerJson(body, 720, true);
        if (stream.selectedHeight != 720 || stream.audioUrl.isEmpty()) return 1;
    }
    const double us = timer.nsecsElapsed() / (1000.0 * iterations);
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0) return 2;
    std::printf("player_bytes=%lld tracks=%lld iterations=%d avg_us=%.2f peak_rss_kib=%ld\n",
                static_cast<long long>(body.size()), static_cast<long long>(tracks.size()),
                iterations, us, usage.ru_maxrss);
}
