#pragma once

#include <glib.h>
#include <functional>
#include <string>
#include <utility>

namespace web {

// Bound the blank initial window and explicit Retry attempts.
// A committed document can keep requests open throughout playback. The
// local Retry document also commits, so track its navigation separately.
class InitialLoad {
    enum class Phase { Page, ErrorRequested, RenderingError, Retry };
    Phase phase = Phase::Page;
    bool landed = false;
    guint timer = 0;
    const guint milliseconds;
    std::function<void()> onTimeout;
    std::string retryTarget;

    void disarm() { g_clear_handle_id(&timer, g_source_remove); }

    void arm() {
        if (timer || phase != Phase::Page || !onTimeout) return;
        if (landed && retryTarget.empty()) return;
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

    void cancel() {
        disarm();
        retryTarget.clear();
    }

    void retry(std::string address) {
        // Even after a successful landing, a user-initiated Retry needs
        // its own deadline. Ordinary in-page navigation stays unbounded.
        retryTarget = std::move(address);
        phase = Phase::Page;
        arm();
    }

    std::string retryAddress(const char *fallback) const {
        return retryTarget.empty() ? std::string(fallback ? fallback : "") : retryTarget;
    }
    bool retrying() const { return !retryTarget.empty() && phase == Phase::Page; }

    void started() {
        if (phase == Phase::ErrorRequested) {
            phase = Phase::RenderingError;
            return;
        }
        phase = Phase::Page;
        arm();
    }

    void committed() {
        cancel();
        if (phase == Phase::Page) landed = true;
        else phase = Phase::Retry;
    }

    bool failed() {
        if (phase != Phase::Page) return false;
        disarm(); // retain the attempted address for the local Retry page
        phase = Phase::ErrorRequested;
        return true;
    }
};

} // namespace web
