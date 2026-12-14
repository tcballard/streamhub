#pragma once

#include <QStringList>
#include <QVariantList>
#include <functional>

// A launcher is a user-owned view of a service. Only the stable ID crosses
// the desktop file boundary. URLs and authentication stay inside StreamHub.
class ProviderApps {
public:
    // A nonempty profile is a self-contained test instance, just like Backend's
    // historyPath. Never consult or modify the desktop of the test runner.
    explicit ProviderApps(const QString &profile = {});
    enum class Result { Ok, Unknown, Conflict, MissingPlayer, WriteFailed, ProfileFailed, Recovery };
    QStringList visible(const QVariantList &services) const;
    Result publish(const QVariantMap &service, bool enabled, const std::function<bool()> &commit) const;
    Result withLock(const std::function<Result()> &operation) const;
    bool safeProfile(const QString &path) const;
    static bool validId(const QString &id);
    static bool validName(const QString &name);
    static QString badge(const QString &name);
private:
    QString m_root;
    bool m_isolated;
    QString sharedEntry(const QString &relative) const;
    Result publishLocked(const QVariantMap &service, bool enabled, const std::function<bool()> &commit) const;
};
