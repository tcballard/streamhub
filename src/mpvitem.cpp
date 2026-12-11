#include "mpvitem.h"
#include "innertube.h"

#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QQuickWindow>
#include <QSysInfo>
#include <QTextStream>
#include <clocale>
#include <mpv/render_gl.h>

namespace {

int totalRamMb() {
    QFile f("/proc/meminfo");
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return 0;
    QTextStream in(&f);
    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (line.startsWith("MemTotal:")) {
            const QStringList parts = line.simplified().split(' ');
            if (parts.size() >= 2)
                return parts[1].toInt() / 1024;
        }
    }
    return 0;
}

void *getProcAddress(void * /*ctx*/, const char *name) {
    QOpenGLContext *glctx = QOpenGLContext::currentContext();
    if (!glctx)
        return nullptr;
    return reinterpret_cast<void *>(glctx->getProcAddress(QByteArray(name)));
}

} // namespace

struct MpvSharedState {
    mpv_handle *mpv = nullptr;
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
            }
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
        mpv_render_context_render(m_mpvGl, params);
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
    mpv_set_option_string(m_mpv, "sub-visibility", "no");
    mpv_set_option_string(m_mpv, "sub-auto", "no");
    mpv_set_option_string(m_mpv, "cache-pause-initial", "no");
    mpv_set_option_string(m_mpv, "network-timeout", "10");
    mpv_set_option_string(m_mpv, "user-agent", InnerTube::kVisionOsUserAgent);

    const int ram = totalRamMb();
    const bool lowRam = (ram > 0 && ram <= 2500);
    const bool lowRamArm = (QSysInfo::currentCpuArchitecture() == "arm64" && lowRam);
    mpv_set_option_string(m_mpv, "cache", "yes");
    if (lowRamArm) {
        mpv_set_option_string(m_mpv, "profile", "fast");
        mpv_set_option_string(m_mpv, "scale", "bilinear");
        mpv_set_option_string(m_mpv, "dscale", "bilinear");
        mpv_set_option_string(m_mpv, "cscale", "bilinear");
        mpv_set_option_string(m_mpv, "framedrop", "vo");
        mpv_set_option_string(m_mpv, "demuxer-max-bytes", "24M");
        mpv_set_option_string(m_mpv, "demuxer-max-back-bytes", "8M");
    } else if (lowRam) {
        mpv_set_option_string(m_mpv, "demuxer-max-bytes", "32M");
        mpv_set_option_string(m_mpv, "demuxer-max-back-bytes", "8M");
    }

    if (mpv_initialize(m_mpv) < 0) {
        mpv_destroy(m_mpv);
        m_mpv = nullptr;
        return;
    }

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

void MpvItem::onMpvEvents() {
    if (!m_mpv)
        return;
    while (true) {
        mpv_event *ev = mpv_wait_event(m_mpv, 0);
        if (!ev || ev->event_id == MPV_EVENT_NONE)
            break;

        if (ev->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            auto *prop = static_cast<mpv_event_property *>(ev->data);
            if (!prop || !prop->data)
                continue;
            const QByteArray name(prop->name);
            if (name == "pause" && prop->format == MPV_FORMAT_FLAG) {
                const bool v = *static_cast<int *>(prop->data) != 0;
                if (v != m_paused) {
                    m_paused = v;
                    emit pausedChanged();
                }
            } else if (name == "paused-for-cache" && prop->format == MPV_FORMAT_FLAG) {
                const bool v = *static_cast<int *>(prop->data) != 0;
                if (v != m_buffering) {
                    m_buffering = v;
                    emit bufferingChanged();
                }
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
            if (!m_buffering) {
                m_buffering = true;
                emit bufferingChanged();
            }
        } else if (ev->event_id == MPV_EVENT_FILE_LOADED) {
            if (m_buffering) {
                m_buffering = false;
                emit bufferingChanged();
            }
        } else if (ev->event_id == MPV_EVENT_END_FILE) {
            auto *ef = static_cast<mpv_event_end_file *>(ev->data);
            m_buffering = false;
            emit bufferingChanged();
            if (ef && ef->reason == MPV_END_FILE_REASON_ERROR) {
                emit playbackError(QString::fromUtf8(mpv_error_string(ef->error)));
            } else if (ef && ef->reason == MPV_END_FILE_REASON_EOF) {
                emit playbackEnded();
            }
        }
    }
}

void MpvItem::loadDirectStream(const QString &videoUrl, const QString &audioUrl,
                               const QString &subtitleUrl) {
    if (!m_mpv || videoUrl.isEmpty())
        return;
    m_buffering = true;
    emit bufferingChanged();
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
    mpv_set_property(m_mpv, "audio-files", MPV_FORMAT_NODE, &audioProp);

    // Defer subtitle download until the user explicitly toggles CC so WebVTT
    // fetching never delays initial video playback.
    m_pendingSubtitleUrl = subtitleUrl;
    m_subtitleAdded = false;
    if (m_subtitlesEnabled) {
        m_subtitlesEnabled = false;
        emit subtitlesEnabledChanged();
    }
    int subVis = 0;
    mpv_set_property_async(m_mpv, 0, "sub-visibility", MPV_FORMAT_FLAG, &subVis);

    const QByteArray v = videoUrl.toUtf8();
    const char *args[] = {"loadfile", v.constData(), "replace", nullptr};
    mpv_command_async(m_mpv, 0, args);
}

void MpvItem::toggleSubtitles() {
    if (!m_mpv)
        return;
    m_subtitlesEnabled = !m_subtitlesEnabled;
    if (m_subtitlesEnabled && !m_subtitleAdded && !m_pendingSubtitleUrl.isEmpty()) {
        const QByteArray sub = m_pendingSubtitleUrl.toUtf8();
        const char *args[] = {"sub-add", sub.constData(), "select", nullptr};
        mpv_command_async(m_mpv, 0, args);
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
    if (!m_mpv)
        return;
    const char *args[] = {"stop", nullptr};
    mpv_command_async(m_mpv, 0, args);
    m_buffering = false;
    emit bufferingChanged();
}

void MpvItem::togglePause() {
    if (!m_mpv)
        return;
    const char *args[] = {"cycle", "pause", nullptr};
    mpv_command_async(m_mpv, 0, args);
}

void MpvItem::seekRelative(double seconds) {
    if (!m_mpv)
        return;
    const QByteArray s = QByteArray::number(seconds, 'f', 1);
    const char *args[] = {"seek", s.constData(), "relative", nullptr};
    mpv_command_async(m_mpv, 0, args);
}

void MpvItem::seekAbsolute(double seconds) {
    if (!m_mpv)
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
