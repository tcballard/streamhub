// Optional offline integration test. Run from the project root with FFmpeg on PATH.
// c++ -std=c++17 -O2 -fPIC -Isrc tests/innertube_media.cpp src/innertube.cpp $(pkg-config --cflags --libs Qt6Core mpv) -o build/innertube_media
// timeout 180 build/innertube_media
#include "innertube.h"
#include "mpvprofile.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <cstdio>
#include <memory>

namespace {
struct Clip {
    int width;
    int height;
    int fps;
    QString name() const { return QString("%1p%2").arg(height).arg(fps); }
};

bool generate(const QTemporaryDir &dir, Clip clip, QByteArray &master, QJsonArray &formats) {
    const auto name = clip.name();
    const auto fps = QString::number(clip.fps);
    QProcess ffmpeg;
    ffmpeg.setWorkingDirectory(dir.path());
    ffmpeg.start("ffmpeg", {
        "-nostdin", "-v", "error", "-filter_threads", "1", "-f", "lavfi", "-i",
        QString("testsrc2=size=%1x%2:rate=%3").arg(clip.width).arg(clip.height).arg(fps),
        "-f", "lavfi", "-i", "sine=frequency=400:sample_rate=44100", "-t", "4",
        "-c:v", "libx264", "-preset", "veryfast", "-threads:v", "2", "-pix_fmt", "yuv420p",
        "-g", fps, "-sc_threshold", "0", "-c:a", "aac", "-threads:a", "1", "-b:a", "96k",
        "-f", "hls", "-hls_time", "1", "-hls_playlist_type", "vod", "-hls_flags", "independent_segments",
        "-master_pl_name", name + "-master.m3u8", "-hls_segment_filename", name + "-%d.ts", name + ".m3u8"
    });
    if (!ffmpeg.waitForFinished(30000)) {
        ffmpeg.kill();
        ffmpeg.waitForFinished(2000);
        return false;
    }
    if (ffmpeg.exitStatus() != QProcess::NormalExit || ffmpeg.exitCode()) return false;
    QFile file(dir.filePath(name + "-master.m3u8"));
    if (!file.open(QIODevice::ReadOnly)) return false;
    for (const auto &line : file.readAll().split('\n')) {
        if (!line.startsWith("#EXT-X-STREAM-INF:")) continue;
        master += line.trimmed() + ",FRAME-RATE=" + fps.toLatin1() + '\n' + name.toLatin1() + ".m3u8\n";
        formats.append(QJsonObject{{"url", "https://media.invalid/" + name + ".m3u8"},
                                   {"height", clip.height}, {"width", clip.width}, {"fps", clip.fps},
                                   {"mimeType", "video/mp4; codecs=\"avc1,mp4a\""},
                                   {"bitrate", clip.height * clip.fps * 50}});
        return true;
    }
    return false;
}

bool decode(const QByteArray &filename, Clip expected) {
    std::unique_ptr<mpv_handle, decltype(&mpv_terminate_destroy)> handle(mpv_create(), mpv_terminate_destroy);
    auto *mpv = handle.get();
    if (!mpv) return false;
    for (const auto &option : cacheOptions)
        if (mpv_set_option_string(mpv, option.name, option.value) < 0) return false;
    for (const auto &option : smallArmOptions)
        if (mpv_set_option_string(mpv, option.name, option.value) < 0) return false;
    for (const char *key : {"config", "load-scripts", "terminal", "ytdl", "hwdec"})
        if (mpv_set_option_string(mpv, key, "no") < 0) return false;
    for (const char *key : {"ao", "vo"})
        if (mpv_set_option_string(mpv, key, "null") < 0) return false;
    if (mpv_initialize(mpv) < 0 || mpv_observe_property(mpv, 1, "time-pos", MPV_FORMAT_DOUBLE) < 0)
        return false;
    const char *command[] = {"loadfile", filename.constData(), nullptr};
    if (mpv_command(mpv, command) < 0) return false;
    QElapsedTimer deadline;
    deadline.start();
    int64_t height = 0;
    double fps = 0, position = 0;
    while (!deadline.hasExpired(12000)) {
        auto *event = mpv_wait_event(mpv, 1);
        if (event->event_id == MPV_EVENT_PLAYBACK_RESTART) {
            mpv_get_property(mpv, "height", MPV_FORMAT_INT64, &height);
            mpv_get_property(mpv, "container-fps", MPV_FORMAT_DOUBLE, &fps);
        } else if (event->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            const auto *prop = static_cast<mpv_event_property *>(event->data);
            if (prop && prop->data && prop->format == MPV_FORMAT_DOUBLE)
                position = *static_cast<double *>(prop->data);
        } else if (event->event_id == MPV_EVENT_END_FILE) {
            const auto *end = static_cast<mpv_event_end_file *>(event->data);
            const bool eof = end && end->reason == MPV_END_FILE_REASON_EOF;
            std::printf("null output   %lldp   %.2f fps   %.2f s   EOF %d\n",
                        static_cast<long long>(height), fps, position, int(eof));
            return eof && height == expected.height && qAbs(fps - expected.fps) < 0.1 && position > 3.5;
        }
    }
    return false;
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid()) return 1;
    constexpr Clip clips[] = {{640, 360, 30}, {854, 480, 30}, {1280, 720, 30}, {1280, 720, 60}};
    QByteArray master = "#EXTM3U\n#EXT-X-VERSION:6\n";
    QJsonArray formats;
    for (const auto clip : clips) {
        if (!generate(dir, clip, master, formats)) {
            std::fprintf(stderr, "Could not generate the FFmpeg H.264/AAC fixture\n");
            return 2;
        }
    }
    const auto player = QJsonDocument(QJsonObject{
        {"playabilityStatus", QJsonObject{{"status", "OK"}}},
        {"streamingData", QJsonObject{{"formats", formats}}}}).toJson();
    const QUrl base("https://media.invalid/combined.m3u8");
    for (const auto clip : clips) {
        const bool automatic = clip.fps == 30;
        const auto hls = InnerTube::parseHlsManifest(master, clip.height, {}, base, automatic);
        const auto direct = InnerTube::parsePlayerJson(player, clip.height, automatic);
        const auto filename = clip.name() + ".m3u8";
        // Only load a known local file after both selectors agree on the fixture.
        if (hls.selectedHeight != clip.height || direct.selectedHeight != clip.height
            || hls.videoUrl != direct.videoUrl || hls.videoUrl != base.resolved(QUrl(filename)).toString())
            return 3;
        if (!decode(QFile::encodeName(dir.filePath(filename)), clip)) return 4;
    }
}
