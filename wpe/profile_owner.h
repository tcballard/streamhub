#pragma once

#include <glib-unix.h>
#include <cerrno>
#include <fcntl.h>
#include <functional>
#include <limits.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include "providers.h"

namespace web {

// Only stable IDs may be used in an app ID or FIFO name. The launcher
// checks the grammar here before looking up the current settings.
inline bool customId(std::string_view id) {
    if (id.size() > 48 || id.substr(0, 7) != "custom-") return false;
    bool word = false;
    for (char c : id.substr(7)) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) word = true;
        else if (word && c == '-') word = false;
        else return false;
    }
    return word;
}

// The old Hub helper and all provider apps share one existing WebKit profile.
// Lock the directory itself before opening any database. An inherited lock
// must never survive exec of a WebKit worker. The two local FIFOs are for
// activation and orderly handoff only, never a URL, title or page contents.
class ProfileOwner {
    int directory = -1;
    std::string runtime;
    struct Channel {
        int fd = -1;
        guint source = 0;
        std::string path;
    } raise, stop;

    static std::string runtimePath(const char *root, const struct stat &profile) {
        if (!S_ISDIR(profile.st_mode) || profile.st_uid != geteuid()) return {};
        return std::string(root) + "/streamhub-wpe-" + std::to_string(profile.st_dev)
                + "-" + std::to_string(profile.st_ino);
    }

    static bool privateRuntime(const std::string &path) {
        struct stat status{};
        return !lstat(path.c_str(), &status) && S_ISDIR(status.st_mode)
            && status.st_uid == geteuid() && !(status.st_mode & 0077);
    }

    static std::string activationPath(const std::string &path, const Site *site) {
        std::string name = path + "/activate-" + (site ? site->id : "");
        // A forgotten service can be added again under the same ID. Only
        // raise the old page if its configured endpoint still matches. No
        // address or navigation state goes into a filename or IPC message.
        if (site && customId(site->id)) {
            g_autofree char *digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, site->url, -1);
            name += '-';
            name += digest;
        }
        return name;
    }

    static int channel(const std::string &name, int access) {
        int fd = open(name.c_str(), access | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) return -1;
        struct stat status{};
        if (fstat(fd, &status) || !S_ISFIFO(status.st_mode) || status.st_uid != geteuid()
            || (status.st_mode & 0077)) {
            close(fd);
            return -1;
        }
        return fd;
    }

    static bool sendActivation(int fd, const std::string &token) {
        const std::string message = validToken(token) ? token + "\n" : "\n";
        const auto n = write(fd, message.data(), message.size());
        close(fd);
        return n == static_cast<ssize_t>(message.size());
    }

    bool listen(Channel &c, const std::string &name) {
        if (mkfifo(name.c_str(), 0600) && errno != EEXIST) return false;
        c.fd = channel(name, O_RDWR);
        if (c.fd < 0) return false;
        c.path = name;
        c.source = g_unix_fd_add(c.fd, G_IO_IN, +[](int fd, GIOCondition, gpointer data) -> gboolean {
            auto &self = *static_cast<ProfileOwner *>(data);
            char buffer[PIPE_BUF];
            const auto n = read(fd, buffer, sizeof buffer);
            if (n <= 0) return G_SOURCE_CONTINUE;
            if (fd == self.stop.fd) {
                if (self.onStop) self.onStop();
            } else {
                self.pending.append(buffer, n);
                for (auto i = self.pending.find('\n'); i != std::string::npos; i = self.pending.find('\n')) {
                    auto token = self.pending.substr(0, i);
                    self.pending.erase(0, i + 1);
                    if (self.onActivate) self.onActivate(validToken(token) ? token : std::string());
                }
                if (self.pending.size() >= PIPE_BUF) self.pending.clear();
            }
            return G_SOURCE_CONTINUE;
        }, this);
        return c.source != 0;
    }

    std::string pending;

    // No creation, locking or release requests. A stale FIFO has no reader,
    // so the non-blocking open fails. Callers handle SIGPIPE on owner exit.
    static bool activateMatch(const char *profile, const char *runtimeRoot, const Site *site,
                              const std::string &token) {
        if (!profile || !runtimeRoot || !*runtimeRoot) return false;
        struct stat status{};
        if (stat(profile, &status)) return false;
        const auto path = runtimePath(runtimeRoot, status);
        if (path.empty() || !privateRuntime(path)) return false;
        const int fd = channel(activationPath(path, site), O_WRONLY);
        return fd >= 0 && sendActivation(fd, token);
    }

public:
    enum class Result { Primary, Activated, Busy, NotReady, Error };
    // Preparing a replacement may need a display. A matching provider can
    // simply ask the existing window to activate without opening another.
    std::function<bool()> beforeHandoff;
    std::function<void()> onStop;
    std::function<void(const std::string &)> onActivate;

    ProfileOwner() = default;
    ProfileOwner(const ProfileOwner &) = delete;
    ProfileOwner &operator=(const ProfileOwner &) = delete;

    static bool validToken(const std::string &token) {
        return token.size() < PIPE_BUF && token.find_first_of("\r\n") == std::string::npos
            && g_utf8_validate(token.c_str(), token.size(), nullptr);
    }

    // The lightweight launcher may raise a matching, already open window.
    // Only built-ins can skip loading settings. A custom service may have
    // been disabled or removed since its window opened.
    static bool activateExisting(const char *profile, const char *runtimeRoot, const Site *site,
                                 const std::string &token) {
        return site && site->id && site == provider(site->id)
            && activateMatch(profile, runtimeRoot, site, token);
    }
    static bool activateSaved(const char *profile, const char *runtimeRoot, const char *id,
                              const std::string &token);

    Result acquire(const char *profile, const char *runtimeRoot, const Site *site,
                   const std::string &token, int timeoutMs = 5000) {
        if (directory >= 0 || !profile || !runtimeRoot || !*runtimeRoot
            || (site && (!site->id || !site->url || !*site->url
                          || (site != provider(site->id) && !customId(site->id))))
            || g_mkdir_with_parents(profile, 0700))
            return Result::Error;
        directory = open(profile, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
        struct stat status{};
        if (directory < 0 || fstat(directory, &status)) return Result::Error;
        runtime = runtimePath(runtimeRoot, status);
        if (runtime.empty() || g_mkdir_with_parents(runtime.c_str(), 0700) || !privateRuntime(runtime))
            return Result::Error;
        const std::string activate = activationPath(runtime, site);
        const std::string release = runtime + "/release";
        const auto deadline = g_get_monotonic_time() + timeoutMs * 1000LL;
        bool requested = false;
        while (flock(directory, LOCK_EX | LOCK_NB)) {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return Result::Error;
            // A live release channel means the owner finished publishing its
            // provider. A full activation pipe must never cause a shutdown.
            const int handoff = channel(release, O_WRONLY);
            if (handoff >= 0) {
                const int same = site ? channel(activate, O_WRONLY) : -1;
                if (same >= 0) {
                    close(handoff);
                    if (sendActivation(same, token)) return Result::Activated;
                } else {
                    if (!requested && beforeHandoff && !beforeHandoff()) {
                        close(handoff);
                        return Result::NotReady;
                    }
                    if (!requested) requested = write(handoff, "\n", 1) == 1;
                    close(handoff);
                }
            }
            if (g_get_monotonic_time() >= deadline) return Result::Busy;
            g_usleep(20000);
        }
        // Publish the matching provider before accepting handoffs. A same-app
        // double click during startup must preserve the first browsing session.
        if ((site && !listen(raise, activate)) || !listen(stop, release)) return Result::Error;
        return Result::Primary;
    }

    ~ProfileOwner() {
        for (auto *c : {&stop, &raise}) {
            if (c->source) g_source_remove(c->source);
            if (c->fd < 0) continue;
            unlink(c->path.c_str());
            close(c->fd);
        }
        if (directory >= 0) close(directory);
    }
};

} // namespace web
