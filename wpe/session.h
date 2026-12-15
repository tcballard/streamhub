#pragma once

#include <QProcess>
#include <QTimer>
#include <functional>
#include <optional>
#include <utility>
#ifdef Q_OS_LINUX
#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>
#endif

// Keep at most one WPE instance using the profile. A replacement starts
// after the previous process exits, even when requests arrive in a burst.
class WpeSession {
public:
    using Done = std::function<void(bool failed)>;

    WpeSession() {
        // A provider or media stack may print signed URLs. Never accumulate
        // child output in memory or forward it to the shell's journal.
        process.setStandardOutputFile(QProcess::nullDevice());
        process.setStandardErrorFile(QProcess::nullDevice());
#ifdef Q_OS_LINUX
        process.setChildProcessModifier([parent = getpid()] {
            if (prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 || getppid() != parent)
                _exit(127);
        });
#endif
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &process, &QProcess::kill);
        QObject::connect(&process, &QProcess::started, &process, [this] {
            if (stopping) {
                timeout.start(1500);
                process.terminate();
                return;
            }
            if (!active.dedicated()) {
                if (!active.url.isEmpty()) process.write(active.url + '\n');
                process.closeWriteChannel();
            }
        });
        QObject::connect(&process, &QProcess::errorOccurred, &process, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) finished(true);
        });
        QObject::connect(&process, &QProcess::finished, &process, [this](int code, QProcess::ExitStatus status) {
            finished(code != 0 || status == QProcess::CrashExit);
        });
    }

    ~WpeSession() {
        process.blockSignals(true);
        if (process.state() == QProcess::Starting) process.waitForStarted(1000);
        if (process.state() != QProcess::NotRunning) {
            process.terminate();
            if (!process.waitForFinished(1500)) {
                process.kill();
                process.waitForFinished(1000);
            }
        }
    }

    // Returning through the compositor can leave a browser in the background.
    // Select should raise the same dedicated page. Only generic (URL)
    // sessions need to reopen. Ignore repeats until focus returns.
    void parentActivated() {
        if (process.state() == QProcess::Running && !stopping) allowReopen = true;
    }

    bool dedicated() const {
        return pending ? pending->dedicated() : !stopping && active.dedicated();
    }

    void open(const QString &program, const QStringList &args, const QByteArray &url, Done done) {
        if (!stopping && active.url == url && active.args == args && active.program == program) {
            if (!allowReopen) return;
            if (active.dedicated() && process.state() == QProcess::Running && process.write("A", 1) == 1) {
                allowReopen = false;
                return;
            }
        }
        pending = Request{program, args, url, std::move(done)};
        if (process.state() == QProcess::NotRunning) start();
        else stop();
    }

    void close() {
        pending.reset();
        if (process.state() != QProcess::NotRunning) stop();
    }

private:
    struct Request {
        QString program;
        QStringList args;
        QByteArray url;
        Done done;
        bool dedicated() const { return args.contains("--provider"); }
    };
    Request active;
    std::optional<Request> pending;
    QProcess process;
    QTimer timeout;
    bool stopping = false;
    bool allowReopen = false;

    void start() {
        allowReopen = false;
        active = std::move(*pending);
        pending.reset();
        // Dedicated providers read their endpoint privately by ID. Only
        // the original generic helper accepts a URL over its input pipe.
        auto args = active.args;
        if (active.dedicated()) args << "--activate-stdin";
        else if (!active.url.isEmpty()) args << "--url-stdin";
        process.start(active.program, args);
    }

    void stop() {
        if (stopping) return;
        stopping = true;
        if (process.state() == QProcess::Running) {
            timeout.start(1500);
            process.terminate();
        }
    }

    void finished(bool failed) {
        timeout.stop();
        const bool report = failed && !stopping;
        stopping = false;
        auto done = std::move(active.done);
        active = {};
        if (pending) start();
        else if (done) done(report);
    }
};
