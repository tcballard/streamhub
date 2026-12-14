#pragma once

#include <glib.h>
#include <functional>
#include <utility>

namespace web {

// A deadline for a blank initial window, not for the lifetime of a page.
// A committed document can keep requests open throughout playback. The
// local Retry document also commits, so track its navigation separately.
class InitialLoad {
    enum class Phase { Opening, ErrorRequested, RenderingError, Retry, Active };
    Phase phase = Phase::Opening;
    guint timer = 0;
    const guint milliseconds;
    std::function<void()> onTimeout;

    void arm() {
        if (timer || phase != Phase::Opening || !onTimeout) return;
        timer = g_timeout_add(milliseconds, +[](gpointer data) -> gboolean {
            auto &self = *static_cast<InitialLoad *>(data);
            self.timer = 0;
            // Mark the local document before cancelling the old transfer.
            // WebKit may emit load-failed synchronously during stop_loading.
            if (self.failed()) self.onTimeout();
            return G_SOURCE_REMOVE;
        }, this);
    }

public:
    explicit InitialLoad(guint duration = 20000) : milliseconds(duration) {}
    InitialLoad(const InitialLoad &) = delete;
    InitialLoad &operator=(const InitialLoad &) = delete;
    ~InitialLoad() { cancel(); }

    void begin(std::function<void()> timeout) {
        onTimeout = std::move(timeout);
        arm();
    }

    void cancel() { g_clear_handle_id(&timer, g_source_remove); }

    void retry() {
        if (phase == Phase::Active) return;
        phase = Phase::Opening;
        arm();
    }

    void started() {
        if (phase == Phase::ErrorRequested) {
            phase = Phase::RenderingError;
            return;
        }
        if (phase == Phase::Retry || phase == Phase::RenderingError) phase = Phase::Opening;
        arm();
    }

    void committed() {
        cancel();
        if (phase == Phase::Opening) phase = Phase::Active;
        else if (phase == Phase::ErrorRequested || phase == Phase::RenderingError) phase = Phase::Retry;
    }

    bool failed() {
        if (phase == Phase::Active) return true; // ordinary post-startup error
        if (phase != Phase::Opening) return false;
        cancel();
        phase = Phase::ErrorRequested;
        return true;
    }
};

} // namespace web
