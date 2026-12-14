#pragma once

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUrl>
#include <QVariantList>
#include <cmath>

namespace tv {
inline bool writePrivate(const QString &path, const QByteArray &bytes) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return false;
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly)
        && file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        && file.write(bytes) == bytes.size() && file.commit();
}

// Only resume a public video ID, never a signed stream URL, local file or arbitrary
// history entry. Do not publish URLs, auth parameters or thumbnails to the shell.
inline QVariantMap resumeEntry(const QVariantList &history) {
    static const QRegularExpression video(
        R"(^https://(?:(?:(?:www|m)\.)?youtube\.com/(?:watch\?v=|shorts/|live/)|youtu\.be/)([\w-]{11})(?:[?&#].*)?$)");
    for (const auto &item : history) {
        auto entry = item.toMap();
        const auto match = video.match(entry.value("url").toString());
        const auto title = entry.value("title").toString().simplified().left(160);
        const auto pos = entry.value("position").toDouble();
        const auto length = entry.value("duration").toDouble();
        if (!match.hasMatch() || title.isEmpty() || !std::isfinite(pos) || !std::isfinite(length)
            || pos < 5 || pos >= length * 0.95 || length - pos < 5)
            continue;
        return {{"url", "https://www.youtube.com/watch?v=" + match.captured(1)},
                {"title", title}, {"position", pos}, {"duration", length}};
    }
    return {};
}

inline bool publish(const QString &path, const QVariantList &history) {
    auto item = resumeEntry(history);
    item.remove("url");
    const auto json = QJsonDocument(QJsonObject::fromVariantMap(item)).toJson(QJsonDocument::Compact);
    QFile previous(path);
    if (previous.open(QIODevice::ReadOnly) && previous.read(json.size()+1) == json
        && !(previous.permissions() & (QFile::ReadGroup | QFile::ReadOther)))
        return true;
    return writePrivate(path, json);
}
}
