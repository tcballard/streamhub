#include <atomic>
#include <unistd.h>
#include <QQuickOpenGLUtils>
#include "deviceprofile.h"
#include "mpvprofile.h"
#include "mpvitem.h"
#include "playbackerror.h"
#include "innertube.h"

#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QQuickWindow>
#include <QTimer>
#include <clocale>
#include <cstdio>
#include <mpv/render_gl.h>

namespace {

// Subtitle commands use the unmodified generation as their reply tag.
constexpr quint64 loadTag = quint64(1) << 63;

qint64 loadEntryId(const mpv_event_command *reply) {
    if (reply && reply->result.format == MPV_FORMAT_NODE_MAP && reply->result.u.list) {
        const auto *map = reply->result.u.list;
        for (int i = 0; i < map->num; ++i) {
            const auto &value = map->values[i];
            if (value.format == MPV_FORMAT_INT64 && QByteArrayView(map->keys[i]) == "playlist_entry_id")
                return value.u.int64;
        }
    }
    // Older libmpv releases send the command reply without returning an
    // entry ID. In that case use the first START_FILE after the reply.
    return 0;
}

void *getProcAddress(void * /*ctx*/, const char *name) {
    QOpenGLContext *glctx = QOpenGLContext::currentContext();
    if (!glctx)
        return nullptr;
    return reinterpret_cast<void *>(glctx->getProcAddress(QByteArray(name)));
}

// A valid video may load even if its independent audio request failed.
// Inspect the demuxed tracks once, without consulting the output device.
bool missingAudioTrack(mpv_handle *mpv) {
    mpv_node tracks{};
    if (mpv_get_property(mpv, "track-list", MPV_FORMAT_NODE, &tracks) < 0) return false;
    bool audio = false;
    bool video = false;
    if (tracks.format == MPV_FORMAT_NODE_ARRAY) {
        for (int i = 0; i < tracks.u.list->num; ++i) {
            const auto &track = tracks.u.list->values[i];
            if (track.format != MPV_FORMAT_NODE_MAP) continue;
            const auto *fields = track.u.list;
            for (int j = 0; j < fields->num; ++j) {
                if (QByteArrayView(fields->keys[j]) != "type" || fields->values[j].format != MPV_FORMAT_STRING)
                    continue;
                const QByteArrayView type(fields->values[j].u.string);
                if (type == "audio") audio = true;
                if (type == "video") video = true;
                break;
            }
        }
    }
    mpv_free_node_contents(&tracks);
    return video && !audio;
}

} // namespace

struct MpvSharedState {
    mpv_handle *mpv = nullptr;
    std::atomic<qint64> renderUs{0}, firstMs{-1}, startMs{0};
    enum class Context { Pending, Ready, Failed };
    std::atomic<Context> context{Context::Pending};
    std::atomic<bool> loaded{false};
    std::atomic<int> frames{0};
    QMutex mutex;
    MpvItem *item = nullptr;

    ~MpvSharedState() {
        if (mpv) {
            mpv_terminate_destroy(mpv);
            mpv = nullptr;
        }
    }
};

class MpvRenderer : public QQuickFramebufferObject::Renderer {
public:
    explicit MpvRenderer(std::shared_ptr<MpvSharedState> state) : m_state(std::move(state)) {}

    ~MpvRenderer() override {
        // Free the OpenGL render context BEFORE releasing m_state so libmpv
        // never aborts in mpv_terminate_destroy() with a live render context.
        if (m_mpvGl) {
            m_state->context = MpvSharedState::Context::Pending;
            mpv_render_context_set_update_callback(m_mpvGl, nullptr, nullptr);
            mpv_render_context_free(m_mpvGl);
            m_mpvGl = nullptr;
        }
    }

    QOpenGLFramebufferObject *createFramebufferObject(const QSize &size) override {
        if (!m_mpvGl && m_state && m_state->mpv) {
            mpv_opengl_init_params glInit{getProcAddress, nullptr};
            mpv_render_param params[] = {
                {MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)},
                {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glInit},
                {MPV_RENDER_PARAM_INVALID, nullptr},
            };
            if (mpv_render_context_create(&m_mpvGl, m_state->mpv, params) >= 0) {
                mpv_render_context_set_update_callback(m_mpvGl, &MpvRenderer::onUpdate, m_state.get());
                m_state->context = MpvSharedState::Context::Ready;
            } else {
                m_state->context = MpvSharedState::Context::Failed;
                qWarning("StreamHub: mpv OpenGL context creation failed");
            }
            // libmpv requires a render context before loadfile. Hand the
            // pending request back to Qt's GUI thread, including on error.
            QMutexLocker lock(&m_state->mutex);
            if (m_state->item)
                QMetaObject::invokeMethod(m_state->item, &MpvItem::startPendingVideo, Qt::QueuedConnection);
        }
        return QQuickFramebufferObject::Renderer::createFramebufferObject(size);
    }

    void render() override {
        if (!m_mpvGl || !m_state)
            return;
        auto *fbo = framebufferObject();
        if (!fbo)
            return;

        mpv_opengl_fbo mpvFbo{
            static_cast<int>(fbo->handle()),
            fbo->width(),
            fbo->height(),
            0,
        };
        int flipY = 1;
        mpv_render_param params[] = {
            {MPV_RENDER_PARAM_OPENGL_FBO, &mpvFbo},
            {MPV_RENDER_PARAM_FLIP_Y, &flipY},
            {MPV_RENDER_PARAM_INVALID, nullptr},
        };
        const auto begin = std::chrono::steady_clock::now();
        const auto flags = mpv_render_context_update(m_mpvGl);
        mpv_render_frame_info info{};
        const bool newFrame = (flags & MPV_RENDER_UPDATE_FRAME)
            && mpv_render_context_get_info(m_mpvGl, {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info}) >= 0
            && (info.flags & MPV_RENDER_FRAME_INFO_PRESENT)
            && !(info.flags & (MPV_RENDER_FRAME_INFO_REDRAW | MPV_RENDER_FRAME_INFO_REPEAT));
        const int result = mpv_render_context_render(m_mpvGl, params);
        QQuickOpenGLUtils::resetOpenGLState();
        m_state->renderUs = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - begin).count();
        if (result < 0) qWarning("mpv render failed: %s", mpv_error_string(result));
        else if (newFrame && m_state->loaded) {
            if (++m_state->frames == 1)
                m_state->firstMs = device::nowMs() - m_state->startMs.load();
        }
    }

private:
    static void onUpdate(void *ctx) {
        auto *state = static_cast<MpvSharedState *>(ctx);
        QMutexLocker lock(&state->mutex);
        if (state->item)
            QMetaObject::invokeMethod(state->item, "update", Qt::QueuedConnection);
    }

    // Order matters: m_state is declared BEFORE m_mpvGl (or destroyed after
    // ~MpvRenderer() body frees m_mpvGl), guaranteeing mpv_render_context_free()
    // always runs strictly before mpv_terminate_destroy().
    std::shared_ptr<MpvSharedState> m_state;
    mpv_render_context *m_mpvGl = nullptr;
};

MpvItem::MpvItem(QQuickItem *parent) : QQuickFramebufferObject(parent) {
    setMirrorVertically(true);
    std::setlocale(LC_NUMERIC, "C");

    m_mpv = mpv_create();
    if (!m_mpv)
        return;

    mpv_set_option_string(m_mpv, "terminal", "no");
    mpv_set_option_string(m_mpv, "vo", "libmpv");
    mpv_set_option_string(m_mpv, "hwdec", "auto-safe");
    mpv_set_option_string(m_mpv, "ytdl", "no");
    mpv_set_option_string(m_mpv, "keep-open", "no");
    if (qEnvironmentVariableIsSet("STREAMHUB_BENCH_FILE") &&
        qEnvironmentVariableIntValue("STREAMHUB_BENCH_SECONDS") > 16)
        mpv_set_option_string(m_mpv, "loop-file", "inf");
    mpv_set_option_string(m_mpv, "sub-visibility", "no");
    mpv_set_option_string(m_mpv, "sub-auto", "no");
    mpv_set_option_string(m_mpv, "cache-pause-initial", "no");
    mpv_set_option_string(m_mpv, "network-timeout", "10");
    mpv_set_option_string(m_mpv, "user-agent", InnerTube::kVisionOsUserAgent);

#ifdef STREAMHUB_TEST_SMALL_ARM
    const bool lowRamArm = true;
#else
    const bool lowRamArm = device::smallArm();
#endif
    for (const auto &option : cacheOptions) {
        if (mpv_set_option_string(m_mpv, option.name, option.value) < 0)
            qWarning("mpv rejected %s", option.name);
    }
    if (lowRamArm) {
        for (const auto &option : smallArmOptions) {
            if (mpv_set_option_string(m_mpv, option.name, option.value) < 0)
                qWarning("mpv rejected %s", option.name);
        }
    } else if (device::lowMemory()) {
        mpv_set_option_string(m_mpv, "demuxer-max-bytes", "32M");
        mpv_set_option_string(m_mpv, "demuxer-max-back-bytes", "8M");
    } else {
        mpv_set_option_string(m_mpv, "demuxer-max-bytes", "48M");
        mpv_set_option_string(m_mpv, "demuxer-max-back-bytes", "12M");
        m_adaptFrameTiming = QSysInfo::currentCpuArchitecture() == "x86_64"
            && QGuiApplication::platformName().startsWith("wayland")
            && !qEnvironmentVariableIsSet("LIBGL_ALWAYS_SOFTWARE");
    }

    if (mpv_initialize(m_mpv) < 0) {
        mpv_destroy(m_mpv);
        m_mpv = nullptr;
        return;
    }

    mpv_observe_property(m_mpv, 0, "seekable", MPV_FORMAT_FLAG);
    mpv_observe_property(m_mpv, 0, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(m_mpv, 0, "paused-for-cache", MPV_FORMAT_FLAG);
    mpv_observe_property(m_mpv, 0, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 0, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 0, "volume", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 0, "speed", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 0, "media-title", MPV_FORMAT_STRING);

    m_state = std::make_shared<MpvSharedState>();
    m_state->mpv = m_mpv;
    m_state->item = this;

    connect(this, &MpvItem::mpvEventsReady, this, &MpvItem::onMpvEvents, Qt::QueuedConnection);
    mpv_set_wakeup_callback(m_mpv, &MpvItem::onWakeup, this);
}

MpvItem::~MpvItem() {
    if (m_state) {
        {
            QMutexLocker lock(&m_state->mutex);
            m_state->item = nullptr;
        }
        if (m_mpv) {
            mpv_set_wakeup_callback(m_mpv, nullptr, nullptr);
            const char *args[] = {"stop", nullptr};
            mpv_command_async(m_mpv, 0, args);
        }
        m_mpv = nullptr;
        // Release our shared_ptr; mpv_terminate_destroy() will run only once
        // MpvRenderer (if created) has freed its mpv_render_context on the render thread.
        m_state.reset();
    }
}

QQuickFramebufferObject::Renderer *MpvItem::createRenderer() const {
    return new MpvRenderer(m_state);
}

void MpvItem::onWakeup(void *ctx) {
    auto *self = static_cast<MpvItem *>(ctx);
    emit self->mpvEventsReady();
}

bool MpvItem::loaded() const {
    return m_state && m_state->loaded.load();
}

void MpvItem::setLoaded(bool value) {
    if (m_state && m_state->loaded.exchange(value) != value)
        emit loadedChanged();
    if (!value && m_seekable) {
        m_seekable = false;
        emit seekableChanged();
    }
}

void MpvItem::reportPlaybackEvent(const char *event) const {
    if (!qEnvironmentVariableIsSet("STREAMHUB_STATS") || !m_state) return;
    const auto start = m_state->startMs.load();
    if (start > 0)
        std::fprintf(stderr, "streamhub-event {\"event\":\"%s\",\"elapsed_ms\":%lld}\n",
                     event, static_cast<long long>(device::nowMs() - start));
}

void MpvItem::setBuffering(bool opening, bool pausedForCache) {
    const bool previous = buffering();
    if (pausedForCache != m_pausedForCache)
        reportPlaybackEvent(pausedForCache ? "cache-start" : "cache-end");
    m_opening = opening;
    m_pausedForCache = pausedForCache;
    if (buffering() != previous) emit bufferingChanged();
}

void MpvItem::reportOpenFailure(quint64 generation) {
    if (generation != m_fileGeneration || m_fileState != FileState::OpenFailed) return;
    m_fileState = FileState::Stopped;
    if (!qEnvironmentVariableIsSet("STREAMHUB_STATS"))
        mpv_request_log_messages(m_mpv, "no");
    const auto message = m_refusalStatus ? playback::refusalMessage(m_refusalStatus)
                                         : tr("Could not open this video.");
    emit playbackError(message, true, m_refusalStatus == 0);
}

void MpvItem::onMpvEvents() {
    if (!m_mpv)
        return;
    while (true) {
        mpv_event *ev = mpv_wait_event(m_mpv, 0);
        if (!ev || ev->event_id == MPV_EVENT_NONE)
            break;

        if (ev->event_id == MPV_EVENT_LOG_MESSAGE) {
            // Never relay log text, signed URLs or response bodies to the log.
            const auto *msg = static_cast<mpv_event_log_message *>(ev->data);
            const QByteArrayView line(msg && msg->text ? msg->text : "");
            // The signed media URL can be denied even after the provider
            // returned a playable manifest. Keep only the status code.
            if ((m_fileState == FileState::Active && !loaded()) || m_fileState == FileState::OpenFailed) {
                constexpr QByteArrayView marker("HTTP error ");
                const auto offset = line.indexOf(marker);
                if (offset >= 0) {
                    const auto status = line.mid(offset + marker.size(), 3).toInt();
                    if (playback::isRefusal(status)) m_refusalStatus = status;
                }
            }
            if (line.contains("HTTP error 403")) reportPlaybackEvent("http-403");
            else if (line.contains("HTTP error 429")) reportPlaybackEvent("http-429");
            else if (line.contains("HTTP error 4")) reportPlaybackEvent("http-4xx");
            else if (line.contains("HTTP error 5")) reportPlaybackEvent("http-5xx");
        } else if (ev->event_id == MPV_EVENT_GET_PROPERTY_REPLY && ev->reply_userdata == m_statsRequest) {
            auto *p = static_cast<mpv_event_property *>(ev->data);
            if (p && p->data && p->format == MPV_FORMAT_STRING)
                m_metrics.insert(p->name, QString::fromUtf8(*static_cast<char **>(p->data)));
            else if (p && p->data && p->format == MPV_FORMAT_NODE &&
                     QByteArrayView(p->name) == "demuxer-cache-state") {
                const auto *node = static_cast<const mpv_node *>(p->data);
                if (node->format == MPV_FORMAT_NODE_MAP && node->u.list) {
                    const auto *map = node->u.list;
                    for (int i = 0; i < map->num; ++i) {
                        const QByteArrayView name(map->keys[i]);
                        const auto &value = map->values[i];
                        if ((name == "total-bytes" || name == "fw-bytes") && value.format == MPV_FORMAT_INT64)
                            m_metrics.insert(QString::fromLatin1(name), QString::number(value.u.int64));
                    }
                }
            }
        } else if (ev->event_id == MPV_EVENT_COMMAND_REPLY && ev->reply_userdata == (loadTag | m_fileGeneration)) {
            // A previous load can be queued in its entirety or superseded
            // before START_FILE. Counting starts cannot identify a new file.
            if (m_fileState != FileState::AwaitingReply) continue;
            if (ev->error < 0) {
                m_fileState = FileState::Stopped;
                setBuffering(false, false);
                emit sourceFailed();
                emit playbackError(QString::fromUtf8(mpv_error_string(ev->error)));
                continue;
            }
            m_entryId = loadEntryId(static_cast<const mpv_event_command *>(ev->data));
            m_fileState = FileState::AwaitingStart;
        } else if (ev->event_id == MPV_EVENT_COMMAND_REPLY && ev->reply_userdata == m_fileGeneration) {
            // Only sub-add is tagged with the current file generation. A late
            // error from an earlier video must not disable this video's CC.
            if (ev->error < 0 && loaded() && m_subtitleAdded) rejectSubtitles();
        } else if (ev->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            auto *prop = static_cast<mpv_event_property *>(ev->data);
            if (!prop || !prop->data)
                continue;
            const QByteArray name(prop->name);
            if (m_fileState != FileState::Active &&
                (name == "seekable" || name == "time-pos" || name == "duration" || name == "media-title"))
                continue;
            if (name == "seekable" && prop->format == MPV_FORMAT_FLAG) {
                const bool v = *static_cast<int *>(prop->data) != 0;
                if (v != m_seekable) {
                    m_seekable = v;
                    emit seekableChanged();
                }
            } else if (name == "pause" && prop->format == MPV_FORMAT_FLAG) {
                const bool v = *static_cast<int *>(prop->data) != 0;
                if (v != m_paused) {
                    m_paused = v;
                    emit pausedChanged();
                }
            } else if (name == "paused-for-cache" && prop->format == MPV_FORMAT_FLAG) {
                if (m_fileState == FileState::Active && (m_opening || loaded()))
                    setBuffering(m_opening, *static_cast<int *>(prop->data) != 0);
            } else if (name == "time-pos" && prop->format == MPV_FORMAT_DOUBLE) {
                const double v = *static_cast<double *>(prop->data);
                if (qAbs(v - m_position) >= 0.25) {
                    m_position = v;
                    emit positionChanged();
                }
            } else if (name == "duration" && prop->format == MPV_FORMAT_DOUBLE) {
                const double v = *static_cast<double *>(prop->data);
                if (v != m_duration) {
                    m_duration = v;
                    emit durationChanged();
                }
            } else if (name == "volume" && prop->format == MPV_FORMAT_DOUBLE) {
                const int v = qRound(*static_cast<double *>(prop->data));
                if (v != m_volume) {
                    m_volume = v;
                    emit volumeChanged();
                }
            } else if (name == "speed" && prop->format == MPV_FORMAT_DOUBLE) {
                const double v = *static_cast<double *>(prop->data);
                if (v != m_speed) {
                    m_speed = v;
                    emit speedChanged();
                }
            } else if (name == "media-title" && prop->format == MPV_FORMAT_STRING) {
                const QString v = QString::fromUtf8(*static_cast<char **>(prop->data));
                if (v != m_mediaTitle) {
                    m_mediaTitle = v;
                    emit mediaTitleChanged();
                }
            }
        } else if (ev->event_id == MPV_EVENT_START_FILE) {
            const auto *start = static_cast<const mpv_event_start_file *>(ev->data);
            if (m_fileState != FileState::AwaitingStart ||
                (m_entryId > 0 && start && start->playlist_entry_id != m_entryId)) continue;
            if (start) m_entryId = start->playlist_entry_id;
            m_fileState = FileState::Active;
            setBuffering(true, m_pausedForCache);
        } else if (ev->event_id == MPV_EVENT_FILE_LOADED) {
            if (m_fileState != FileState::Active) continue;
            if (!qEnvironmentVariableIsSet("STREAMHUB_STATS"))
                mpv_request_log_messages(m_mpv, "no");
            reportPlaybackEvent("loaded");
            if (m_expectAudio && missingAudioTrack(m_mpv)) {
                reportPlaybackEvent("audio-unavailable");
                emit audioUnavailable();
            }
            int flag = 0;
            if (mpv_get_property(m_mpv, "seekable", MPV_FORMAT_FLAG, &flag) >= 0 && bool(flag) != m_seekable) {
                m_seekable = flag;
                emit seekableChanged();
            }
            m_checkFrameTiming = m_adaptFrameTiming;
            setLoaded(true);
            // A file can be open while mpv is still waiting for packets.
            setBuffering(false, m_pausedForCache);
        } else if (ev->event_id == MPV_EVENT_PLAYBACK_RESTART && m_checkFrameTiming && loaded()) {
            // Check once after the decoder has actually started. libmpv
            // waits on Qt Quick's render thread. Starting that wait later
            // lets controls draw between frames without disabling A/V sync.
            // The file-local option reverts on the next load.
            m_checkFrameTiming = false;
            double fps = 0;
            if (mpv_get_property(m_mpv, "container-fps", MPV_FORMAT_DOUBLE, &fps) < 0) continue;
            auto *decoder = mpv_get_property_string(m_mpv, "hwdec-current");
            if (!decoder) continue;
            const bool shorter = device::shortRenderWait(fps, decoder);
            mpv_free(decoder);
            if (shorter && mpv_set_property_string(m_mpv, "file-local-options/video-timing-offset", "0.020") < 0)
                qWarning("mpv rejected video-timing-offset");
        } else if (ev->event_id == MPV_EVENT_END_FILE) {
            auto *ef = static_cast<mpv_event_end_file *>(ev->data);
            if (m_fileState != FileState::Active || !ef ||
                (m_entryId > 0 && ef->playlist_entry_id != m_entryId)) continue;
            if (ef->reason == MPV_END_FILE_REASON_REDIRECT) {
                m_entryId = ef->playlist_insert_id;
                m_fileState = FileState::AwaitingStart;
                continue;
            }
            m_fileState = FileState::Stopped;
            const bool hadLoaded = loaded();
            setLoaded(false);
            setBuffering(false, false);
            if (ef->reason == MPV_END_FILE_REASON_ERROR) {
                emit sourceFailed();
                reportPlaybackEvent(hadLoaded ? "playback-error" : "open-error");
                if (!hadLoaded && ef->error == MPV_ERROR_LOADING_FAILED) {
                    m_fileState = FileState::OpenFailed;
                    // libmpv may queue the HTTP diagnostic just after END_FILE.
                    // Wait only on failure, and ignore a replaced or stopped file.
                    QTimer::singleShot(60, this, [this, generation = m_fileGeneration] {
                        reportOpenFailure(generation);
                    });
                } else {
                    emit playbackError(QString::fromUtf8(mpv_error_string(ef->error)));
                }
            } else if (ef->reason == MPV_END_FILE_REASON_EOF) {
                emit playbackEnded();
            }
        }
    }
}

void MpvItem::loadDirectStream(const QString &videoUrl, const QString &audioUrl,
                               const QString &subtitleUrl, qint64 selectedAt, int height) {
    if (!m_mpv || videoUrl.isEmpty()) {
        emit playbackError(tr("Playback error"));
        return;
    }
    m_fileState = FileState::AwaitingReply;
    setLoaded(false);
    setBuffering(true, false);
    m_state->startMs = selectedAt > 0 ? selectedAt : device::nowMs();
    // 1080p can exhaust the first packets before playback settles. Wait
    // for mpv's short initial cushion there, reset for the next lower stream.
    int initial = height > 720;
    if (mpv_set_property(m_mpv, "cache-pause-initial", MPV_FORMAT_FLAG, &initial) < 0)
        qWarning("mpv rejected cache-pause-initial");
    reportPlaybackEvent(audioUrl.isEmpty() ? "open" : "open-split");
    m_state->firstMs = -1;
    m_state->frames = 0;
    ++m_fileGeneration;
    m_refusalStatus = 0;
    ++m_statsRequest;
    m_propertiesMs = -1;
    m_metrics.clear();
    m_position = 0.0;
    m_duration = 0.0;
    emit positionChanged();
    emit durationChanged();

    // Set audio-files via MPV_FORMAT_NODE_ARRAY so commas inside YouTube URLs
    // (e.g. sparams=expire,ei,ip,...) are never split into bogus URLs.
    const QByteArray a = audioUrl.toUtf8();
    mpv_node audioItem{};
    audioItem.format = MPV_FORMAT_STRING;
    audioItem.u.string = const_cast<char *>(a.constData());

    mpv_node_list audioList{};
    audioList.num = a.isEmpty() ? 0 : 1;
    audioList.values = a.isEmpty() ? nullptr : &audioItem;

    mpv_node audioProp{};
    audioProp.format = MPV_FORMAT_NODE_ARRAY;
    audioProp.u.list = &audioList;
    const int audioResult = mpv_set_property(m_mpv, "audio-files", MPV_FORMAT_NODE, &audioProp);
    if (audioResult < 0 && (m_expectAudio || !a.isEmpty())) {
        // Never start a new picture with a previous clip's external sound.
        stop();
        emit playbackError(tr("Could not prepare the audio track."));
        return;
    }
    m_expectAudio = !a.isEmpty();

    // Defer subtitle download until the user explicitly toggles CC so WebVTT
    // fetching never delays initial video playback.
    m_pendingSubtitleUrl = subtitleUrl;
    emit captionsAvailableChanged();
    m_subtitleAdded = false;
    if (m_subtitlesEnabled) {
        m_subtitlesEnabled = false;
        emit subtitlesEnabledChanged();
    }
    int subVis = 0;
    mpv_set_property_async(m_mpv, 0, "sub-visibility", MPV_FORMAT_FLAG, &subVis);

    m_pendingVideo = videoUrl;
    startPendingVideo();
}

void MpvItem::startPendingVideo() {
    if (!m_mpv || m_pendingVideo.isEmpty())
        return;
    const auto context = m_state->context.load();
    if (context == MpvSharedState::Context::Pending) {
        update();
        return;
    }
    const QByteArray url = m_pendingVideo.toUtf8();
    m_pendingVideo.clear();
    mpv_request_log_messages(m_mpv, "warn");
    const char *args[] = {"loadfile", url.constData(), "replace", nullptr};
    const int result = context == MpvSharedState::Context::Failed
        ? MPV_ERROR_VO_INIT_FAILED : mpv_command_async(m_mpv, loadTag | m_fileGeneration, args);
    if (result < 0) {
        m_fileState = FileState::Stopped;
        setBuffering(false, false);
        emit playbackError(QString::fromUtf8(mpv_error_string(result)));
    }
}

void MpvItem::setCaptionInset(bool value) {
    if (m_captionInset == value || !m_mpv) return;
    m_captionInset = value;
    // Leave the lower fifth free for the 720p TV progress overlay.
    double position = value ? 80.0 : 100.0;
    mpv_set_property_async(m_mpv, 0, "sub-pos", MPV_FORMAT_DOUBLE, &position);
}

void MpvItem::rejectSubtitles() {
    m_pendingSubtitleUrl.clear();
    m_subtitleAdded = false;
    m_subtitlesEnabled = false;
    int hidden = 0;
    mpv_set_property_async(m_mpv, 0, "sub-visibility", MPV_FORMAT_FLAG, &hidden);
    emit captionsAvailableChanged();
    emit subtitlesEnabledChanged();
    emit captionsUnavailable();
}

void MpvItem::toggleSubtitles() {
    if (!loaded() || !captionsAvailable())
        return;
    m_subtitlesEnabled = !m_subtitlesEnabled;
    if (m_subtitlesEnabled && !m_subtitleAdded && !m_pendingSubtitleUrl.isEmpty()) {
        const QByteArray sub = m_pendingSubtitleUrl.toUtf8();
        const char *args[] = {"sub-add", sub.constData(), "select", nullptr};
        if (mpv_command_async(m_mpv, m_fileGeneration, args) < 0) {
            rejectSubtitles();
            return;
        }
        m_subtitleAdded = true;
    }
    int flag = m_subtitlesEnabled ? 1 : 0;
    mpv_set_property_async(m_mpv, 0, "sub-visibility", MPV_FORMAT_FLAG, &flag);
    emit subtitlesEnabledChanged();
}

void MpvItem::loadUrl(const QString &url) {
    loadDirectStream(url, {}, {});
}

void MpvItem::stop() {
    m_pendingVideo.clear();
    m_fileState = FileState::Stopped;
    setLoaded(false);
    if (!m_mpv)
        return;
    const char *args[] = {"stop", nullptr};
    mpv_command_async(m_mpv, 0, args);
    int unpaused = 0;
    mpv_set_property_async(m_mpv, 0, "pause", MPV_FORMAT_FLAG, &unpaused);
    setBuffering(false, false);
}

void MpvItem::togglePause() {
    if (!loaded())
        return;
    const char *args[] = {"cycle", "pause", nullptr};
    mpv_command_async(m_mpv, 0, args);
}

void MpvItem::seekRelative(double seconds) {
    if (!loaded() || !m_seekable)
        return;
    const QByteArray s = QByteArray::number(seconds, 'f', 1);
    // mpv's default relative seek snaps to a keyframe. A five-second
    // forward/back pair could otherwise leave a paused stream seconds away.
    const char *args[] = {"seek", s.constData(), "relative+exact", nullptr};
    mpv_command_async(m_mpv, 0, args);
}

void MpvItem::seekAbsolute(double seconds) {
    if (!m_mpv || !m_seekable)
        return;
    const QByteArray s = QByteArray::number(seconds, 'f', 1);
    const char *args[] = {"seek", s.constData(), "absolute", nullptr};
    mpv_command_async(m_mpv, 0, args);
}

void MpvItem::setVolume(int vol) {
    if (!m_mpv)
        return;
    double v = qBound(0, vol, 130);
    mpv_set_property_async(m_mpv, 0, "volume", MPV_FORMAT_DOUBLE, &v);
}

void MpvItem::setSpeed(double rate) {
    if (!m_mpv)
        return;
    double r = qBound(0.25, rate, 3.0);
    mpv_set_property_async(m_mpv, 0, "speed", MPV_FORMAT_DOUBLE, &r);
}

QString MpvItem::sampleStats() {
    if (!m_mpv || !m_state) return QStringLiteral("mpv unavailable");
    const auto now = device::nowMs();
    const auto start = m_state->startMs.load();
    const auto cpu = std::clock();
    const double usage = m_lastMs && now > m_lastMs
        ? (cpu - m_lastCpu) * 100000.0 / CLOCKS_PER_SEC / (now - m_lastMs) : 0;
    m_lastMs = now;
    m_lastCpu = cpu;
    QFile stat("/proc/self/statm");
    const auto rss = stat.open(QIODevice::ReadOnly)
        ? stat.readAll().simplified().split(' ').value(1).toLongLong() * sysconf(_SC_PAGESIZE) / 1048576 : 0;
    auto v = [this](const char *key) { return m_metrics.value(key, "-"); };
    QString text = QString("%1p  %2  hw %3  %4 fps\nRendered %5  drops VO %6 / decoder %7\n"
                           "CPU %8%  RSS %9 MiB  render %10 ms\nFirst frame %11 ms  cache %12 s  %13 B/s")
        .arg(v("height"), v("video-codec"), v("hwdec-current"), v("estimated-vf-fps"),
             QString::number(m_state->frames.load()), v("frame-drop-count"), v("decoder-frame-drop-count"))
        .arg(qRound(usage)).arg(rss).arg(m_state->renderUs.load() / 1000., 0, 'f', 2)
        .arg(m_state->firstMs.load()).arg(v("demuxer-cache-duration"), v("cache-speed"));
    if (qEnvironmentVariableIsSet("STREAMHUB_STATS")) {
        QJsonObject sample{{"first_ms", m_state->firstMs.load()}, {"render_us", m_state->renderUs.load()},
                           {"elapsed_ms", start > 0 ? now - start : -1}, {"properties_ms", m_propertiesMs},
                           {"frames", m_state->frames.load()}, {"cpu", qRound(usage)}, {"rss_mib", rss},
                           {"position", m_position}};
        for (auto it = m_metrics.cbegin(); it != m_metrics.cend(); ++it)
            sample.insert(it.key(), it.value());
        // The TV's Qt sends qInfo to journald, so neither TV Check nor
        // the SSH benchmark can score it. Keep each sample on stderr.
        const QByteArray json = QJsonDocument(sample).toJson(QJsonDocument::Compact);
        std::fprintf(stderr, "streamhub-stats %s\n", json.constData());
    }

    // The next sample reports these asynchronous replies. Give each batch its
    // own timestamp and id so delayed replies cannot mix measurement periods.
    m_metrics.clear();
    ++m_statsRequest;
    m_propertiesMs = start > 0 ? device::nowMs() - start : -1;
    for (const char *key : {"video-codec", "hwdec-current", "height",
                            "frame-drop-count", "decoder-frame-drop-count", "demuxer-cache-duration",
                            "cache-speed", "estimated-vf-fps"})
        mpv_get_property_async(m_mpv, m_statsRequest, key, MPV_FORMAT_STRING);
    if (qEnvironmentVariableIsSet("STREAMHUB_STATS")) {
        mpv_get_property_async(m_mpv, m_statsRequest, "demuxer-cache-state", MPV_FORMAT_NODE);
        mpv_get_property_async(m_mpv, m_statsRequest, "avsync", MPV_FORMAT_STRING);
        mpv_get_property_async(m_mpv, m_statsRequest, "video-timing-offset", MPV_FORMAT_STRING);
    }
    return text;
}
