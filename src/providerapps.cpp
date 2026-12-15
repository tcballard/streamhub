#include "providerapps.h"
#include "../wpe/custom_site.h"
#include "../wpe/providers.h"

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStandardPaths>
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <optional>
#include <sys/stat.h>
#include <sys/file.h>
#include <unistd.h>

namespace {
const QString desktopDir = QStringLiteral("/applications/");
const QString iconDir = QStringLiteral("/icons/hicolor/scalable/apps/");
const QString prefix = QStringLiteral("org.omarchy.streamhub-");
constexpr qsizetype maxBytes = 64 * 1024;
using Content = std::optional<QByteArray>;

QByteArray resource(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

// No source text is used as an executable, an argument or a path.
QByteArray entry(const QVariantMap &service, bool managed, bool hidden = false) {
    const QString id = service.value("id").toString();
    const QString app = prefix + id;
    const QString title = id == "youtube" ? QStringLiteral("YouTube (StreamHub)") : service.value("name").toString();
    const QString name = QString(title).replace('\\', QStringLiteral("\\\\"));
    const QString command = id == "youtube" ? QStringLiteral("--youtube") : "--provider " + id;
    const QString comment = id == "youtube" ? QStringLiteral("Search YouTube and watch videos in the native StreamHub player")
                                              : "Open " + name + " in the StreamHub web player";
    const QString keywords = id == "youtube" ? QStringLiteral("YouTube;Video") :
                             id == "iplayer" ? QStringLiteral("BBC;iPlayer;TV") : QStringLiteral("Video;TV");
    QString data = "[Desktop Entry]\nType=Application\nName=" + name +
        "\nGenericName=Video Player\nComment=" + comment +
        "\nExec=streamhub-open " + command + "\nTryExec=streamhub-open\nIcon=" + app +
        (managed && !hidden ? "-managed" : "") +
        "\nTerminal=false\nCategories=AudioVideo;Video;Player;\nKeywords=StreamHub;" + keywords +
        ";\nStartupWMClass=" + app + "\n";
    if (managed) data += "X-StreamHub-Managed=true\n";
    if (hidden) data += "Hidden=true\nNoDisplay=true\n";
    return data.toUtf8();
}

QByteArray icon(const QVariantMap &service) {
    const QString id = service.value("id").toString();
    if (!service.value("custom").toBool() && !service.value("icon").toString().isEmpty())
        return resource(":/icons/" + id + ".svg");
    const QColor color(service.value("color").toString());
    const QColor bg = color.isValid() ? color : QColor("#7aa2f7");
    const auto badge = ProviderApps::badge(service.value("name").toString());
    const auto fg = qGray(bg.rgb()) > 155 ? QStringLiteral("#16171a") : QStringLiteral("#ffffff");
    return ("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"96\" height=\"96\" viewBox=\"0 0 96 96\">"
            "<rect width=\"96\" height=\"96\" fill=\"" + bg.name() +
            "\"/><text x=\"48\" y=\"63\" text-anchor=\"middle\" font-family=\"sans-serif\" "
            "font-size=\"38\" font-weight=\"bold\" fill=\"" + fg + "\">" +
            badge.toHtmlEscaped() + "</text></svg>\n").toUtf8();
}

bool readFile(const QString &path, Content &result, bool owned = true) {
    result.reset();
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return errno == ENOENT;
    QFile file;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        return false;
    }
    struct stat info{};
    if (::fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_size < 1 || info.st_size > maxBytes
        || (owned && (info.st_uid != ::getuid() || info.st_nlink != 1))) return false;
    result = file.read(info.st_size + 1);
    return file.error() == QFile::NoError && result->size() == info.st_size;
}

// Resolve existing ancestors before mkdir. A broken link must not be followed
// or replaced, even when the intended desktop file does not yet exist.
bool safeParent(const QString &path) {
    auto parent = QFileInfo(path).absolutePath();
    while (parent != "/") {
        const QFileInfo info(parent);
        if (info.isSymLink()) return false;
        if (info.exists()) return info.isDir() && info.canonicalFilePath() == parent
            && info.ownerId() == ::getuid() && !(info.permissions() & (QFile::WriteGroup | QFile::WriteOther));
        parent = info.absolutePath();
    }
    return false;
}

struct Change {
    QString path;
    Content old, next;

    bool apply(bool reverse = false) const {
        const auto &expected = reverse ? next : old;
        const auto &desired = reverse ? old : next;
        if (expected == desired) return true;
        Content current;
        if (!safeParent(path) || !readFile(path, current) || current != expected) return false;
        if (!desired) return QFile::remove(path);
        if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !safeParent(path)) return false;
        QSaveFile file(path);
        file.setDirectWriteFallback(false);
        if (!file.open(QIODevice::WriteOnly) || file.write(*desired) != desired->size()) return false;
        return readFile(path, current) && current == expected && file.commit();
    }
};

bool visibleEntry(const QByteArray &bytes, const QString &id) {
    // Match gtk-launch's key-file syntax, including whitespace and CRLF.
    // Actions may have independent Exec keys. Only the main group counts.
    g_autoptr(GKeyFile) file = g_key_file_new();
    if (bytes.contains('\0') || !g_key_file_load_from_data(file, bytes.constData(), bytes.size(),
                                                           G_KEY_FILE_NONE, nullptr)) return false;
    constexpr auto group = G_KEY_FILE_DESKTOP_GROUP;
    if (g_key_file_get_boolean(file, group, "Hidden", nullptr)
        || g_key_file_get_boolean(file, group, "NoDisplay", nullptr)) return false;
    g_autofree char *type = g_key_file_get_string(file, group, "Type", nullptr);
    if (g_strcmp0(type, "Application")) return false;
    g_autofree char *command = g_key_file_get_string(file, group, "Exec", nullptr);
    const QByteArray expected = id == "youtube" ? QByteArray("streamhub-open --youtube")
                                                : "streamhub-open --provider " + id.toUtf8();
    return command && expected == command;
}
} // namespace

ProviderApps::ProviderApps(const QString &profile)
    : m_root(profile.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                               : QFileInfo(profile).absolutePath() + "/launcher-data"),
      m_isolated(!profile.isEmpty()) {}

bool ProviderApps::validId(const QString &id) {
    static const QRegularExpression custom(R"(\Acustom-[a-z0-9]+(?:-[a-z0-9]+)*\z)");
    if (id.isEmpty() || id.size() > 48) return false;
    return id == "youtube" || web::provider(id.toStdString()) || custom.match(id).hasMatch();
}

bool ProviderApps::validName(const QString &name) {
    return name.isValidUtf16() && web::custom::validName(name.toStdString());
}

QString ProviderApps::badge(const QString &name) {
    // Elide at Unicode scalar boundaries before XML escaping.
    const auto scalars = name.toStdU32String();
    return QString::fromUcs4(scalars.data(), std::min<qsizetype>(2, scalars.size())).toUpper();
}

QString ProviderApps::sharedEntry(const QString &relative) const {
    if (m_isolated) return {};
    const auto roots = QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation);
    for (const auto &base : roots)
        if (base != m_root && QFileInfo::exists(base + relative)) return base + relative;
    return {};
}

QStringList ProviderApps::visible(const QVariantList &services) const {
    QStringList result;
    for (const auto &item : services) {
        const auto id = item.toMap().value("id").toString();
        if (!validId(id)) continue;
        const QString relative = desktopDir + prefix + id + ".desktop";
        Content bytes;
        if (!readFile(m_root + relative, bytes)) continue;
        if (!bytes) {
            const auto system = sharedEntry(relative);
            if (!system.isEmpty()) readFile(system, bytes, false);
        }
        if (bytes && visibleEntry(*bytes, id)) result.append(id);
    }
    return result;
}

bool ProviderApps::safeProfile(const QString &path) const {
    if (!safeParent(path) || (!m_isolated && !safeParent(QFileInfo(path).absolutePath()))) return false;
    struct stat info{};
    if (::lstat(QFile::encodeName(path).constData(), &info)) return errno == ENOENT;
    return S_ISREG(info.st_mode) && info.st_uid == ::getuid() && info.st_nlink == 1;
}

ProviderApps::Result ProviderApps::withLock(const std::function<Result()> &operation) const {
    // Share the per-user advisory lock with the package installer.
    const QString home = m_isolated ? QFileInfo(m_root).absolutePath() : QDir::homePath();
    const int fd = ::open(QFile::encodeName(home).constData(), O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return Result::WriteFailed;
    const auto unlock = qScopeGuard([fd] { ::close(fd); });
    if (::flock(fd, LOCK_EX | LOCK_NB)) return Result::WriteFailed;
    return operation();
}

ProviderApps::Result ProviderApps::publish(const QVariantMap &service, bool enabled,
                                           const std::function<bool()> &commit) const {
    return withLock([&] { return publishLocked(service, enabled, commit); });
}

ProviderApps::Result ProviderApps::publishLocked(const QVariantMap &service, bool enabled,
                                                 const std::function<bool()> &commit) const {
    const QString id = service.value("id").toString();
    const bool custom = service.value("custom").toBool();
    if (m_root.isEmpty() || !QDir::isAbsolutePath(m_root) || !validId(id)
        || custom != id.startsWith("custom-") || !validName(service.value("name").toString()))
        return Result::Unknown;
    if (enabled && !m_isolated) {
        const QString bin = QCoreApplication::applicationDirPath() + "/";
        const QString player = id == "youtube" ? "streamhub-youtube" : "streamhub-wpe";
        if (!QFileInfo(bin + "streamhub-open").isExecutable() || !QFileInfo(bin + player).isExecutable())
            return Result::MissingPlayer;
    }
    const QString relative = desktopDir + prefix + id + ".desktop";
    const QString shared = sharedEntry(relative);
    Change desktop{m_root + relative, {}, {}};
    Change image{m_root + iconDir + prefix + id + "-managed.svg", {}, {}};
    if (!safeParent(desktop.path) || !readFile(desktop.path, desktop.old)) return Result::Conflict;
    const auto packaged = entry(service, false);
    const auto shown = entry(service, true);
    const auto hidden = entry(service, true, true);
    const bool localPackage = !custom && desktop.old == packaged;
    if (desktop.old && !localPackage && desktop.old != shown && desktop.old != hidden)
        return Result::Conflict;
    // Keep explicit built-in opt-outs even if a later installer seeds more
    // providers. A custom launcher can never be supplied by a package.
    bool inherited = false;
    if (!shared.isEmpty()) {
        Content external;
        if (custom || !readFile(shared, external, false) || !external || !visibleEntry(*external, id))
            return Result::Conflict;
        inherited = true;
    }
    if (enabled) {
        if (localPackage) desktop.next = desktop.old;
        else if (inherited) desktop.next.reset();
        else if (!custom && desktop.old == hidden && QFileInfo::exists(m_root + iconDir + prefix + id + ".svg"))
            desktop.next = packaged;
        else desktop.next = shown;
    } else if (!custom) {
        desktop.next = hidden;
    }

    // The app's private icon suffix never collides with a packaged icon.
    const bool writingIcon = desktop.next == shown;
    if (writingIcon || desktop.old == shown) {
        const auto art = icon(service);
        if (art.isEmpty() || !safeParent(image.path) || !readFile(image.path, image.old)
            || (image.old && image.old != art)) return Result::Conflict;
        if (writingIcon) image.next = art;
    }
    // Publish the desktop entry last and remove it first. If the profile
    // save fails, only reverse writes that still contain our exact data.
    const auto &first = writingIcon ? image : desktop;
    const auto &second = writingIcon ? desktop : image;
    if (!first.apply()) return Result::WriteFailed;
    if (!second.apply()) return first.apply(true) ? Result::WriteFailed : Result::Recovery;
    if (commit()) return Result::Ok;
    const bool undone = second.apply(true);
    return first.apply(true) && undone ? Result::ProfileFailed : Result::Recovery;
}
