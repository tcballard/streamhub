#pragma once
#include <QCoreApplication>
#include <QFile>
#include <QSysInfo>
#include <QStandardPaths>
#include <chrono>

namespace device {
inline qint64 nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
inline int memoryMiB(const QByteArray &info) {
    for (const auto &line : info.split('\n'))
        if (line.startsWith("MemTotal:"))
            return line.simplified().split(' ').value(1).toInt() / 1024;
    return 0;
}
inline bool lowMemory() {
    static const int ram = [] {
        QFile file("/proc/meminfo");
        return file.open(QIODevice::ReadOnly) ? memoryMiB(file.readAll()) : 0;
    }();
    return ram > 0 && ram <= 2500;
}
inline bool shortRenderWait(double fps, QByteArrayView decoder) {
    // Includes 24000/1001 and 30000/1001. Higher rates showed no useful
    // improvement in control latency. Leave unmeasured decoders alone.
    return fps >= 23.9 && fps <= 30.1 && decoder == "vaapi-copy";
}
inline bool j42d(const QByteArray &description) {
    const auto lower = description.toLower();
    return lower.contains("apple tv hd") || lower.contains("appletv5,3") || lower.contains("j42d");
}
inline bool smallArm() {
    static const bool constrained = [] {
        if (QSysInfo::currentCpuArchitecture() != "arm64") return false;
        if (lowMemory()) return true;
        // Keep the GX6450 safeguards when procfs memory data is unavailable.
        for (const auto *path : {"/proc/device-tree/compatible", "/proc/device-tree/model"}) {
            QFile file(path);
            if (file.open(QIODevice::ReadOnly) && j42d(file.read(512))) return true;
        }
        return false;
    }();
    return constrained;
}
inline bool appleTvModel(const QByteArray &model) {
    const auto lower = model.toLower();
    return lower.contains("apple tv") || lower.contains("appletv") || lower.contains("j42d")
        || lower.contains("j105") || lower.contains("j305") || lower.contains("j255");
}
inline bool tv() {
    if (QCoreApplication::instance() && QCoreApplication::arguments().contains("--tv")) return true;
    const auto form = qEnvironmentVariable("STREAMHUB_FORM_FACTOR").trimmed().toLower();
    if (form == "desktop" || form == "laptop" || form == "phone" || form == "tablet") return false;
    if (form == "tv" || qEnvironmentVariable("OMARCHY_FORM_FACTOR") == "tv") return true;
    static const bool appleTv = [] {
        QFile model("/proc/device-tree/model");
        return model.open(QIODevice::ReadOnly) && appleTvModel(model.read(256));
    }();
    return appleTv;
}
inline int height(int fallback) {
    int h = qEnvironmentVariableIntValue("STREAMHUB_MAX_HEIGHT");
    if (h == 0 && (smallArm() || tv())) {
        const auto state = QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation);
        QFile profile(state + "/orch-dev/playback-height");
        if (profile.open(QIODevice::ReadOnly)) h = profile.read(16).trimmed().toInt();
    }
    return h == 360 || h == 480 || h == 720 || h == 1080 ? h : fallback;
}
}
