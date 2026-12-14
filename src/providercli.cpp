#include "providercli.h"
#include "backend.h"
#include "../wpe/custom_site.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTextStream>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
constexpr auto usage =
    "streamhub apps list [--json]\n"
    "streamhub apps enable ID [--json]\n"
    "streamhub apps disable ID [--json]\n"
    "streamhub apps import FILE.json [--json]\n"
    "Import accepts name, url and optional id (custom-...), color (#rrggbb) and engine (wpe).\n"
    "Disabling hides the app and retains its account and configuration.\n";

// Imports are data only. Never run a command, fetch an icon or print a URL.
bool importFile(Backend &backend, const QString &path) {
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    QFile file;
    if (!file.open(fd, QIODevice::ReadOnly, QFile::AutoCloseHandle)) {
        ::close(fd);
        return false;
    }
    struct stat info{};
    if (::fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_size < 2 || info.st_size > 16384)
        return false;
    const auto bytes = file.read(info.st_size + 1);
    if (bytes.size() != info.st_size || file.error() != QFile::NoError) return false;
    const auto doc = QJsonDocument::fromJson(bytes);
    if (!doc.isObject()) return false;
    const auto object = doc.object();
    const QStringList keys = {"id", "name", "engine", "color", "url"};
    if (qsizetype(web::custom::members(bytes.toStdString())) != object.size()) return false;
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!keys.contains(it.key()) || !it.value().isString() || it.value().toString().isEmpty())
            return false;
    const auto color = object.value("color").toString();
    static const QRegularExpression tint(R"(\A#[0-9a-fA-F]{6}\z)");
    if (object.value("engine").toString("wpe") != "wpe" || (!color.isEmpty() && !tint.match(color).hasMatch()))
        return false;
    return backend.importProvider(object.value("name").toString(), object.value("url").toString(),
                                  color, object.value("id").toString());
}
} // namespace

int runProviderCli(QStringList args) {
    QTextStream out(stdout), err(stderr);
    if (args == QStringList{"--help"} || args == QStringList{"-h"}) {
        out << usage;
        return 0;
    }
    const bool json = args.removeOne("--json");
    const QString action = args.isEmpty() ? "list" : args.takeFirst();
    const bool toggle = action == "enable" || action == "disable";
    if (!(action == "list" && args.isEmpty()) && !((toggle || action == "import") && args.size() == 1)) {
        err << usage;
        return 2;
    }
    Backend backend(nullptr, {}, nullptr, false, true);
    backend.refreshProviderApps();
    if (!backend.servicesWritable() ||
        (toggle && !backend.setProviderApp(args.first(), action == "enable")) ||
        (action == "import" && !importFile(backend, args.first()))) {
        err << (backend.providerError().isEmpty() ? QStringLiteral("Invalid provider file.") : backend.providerError()) << '\n';
        return 1;
    }

    const auto shown = backend.providerApps();
    QJsonArray rows;
    for (const auto &item : backend.allServices()) {
        const auto service = item.toMap();
        const auto id = service.value("id").toString();
        const auto name = service.value("name").toString();
        const bool enabled = shown.contains(id);
        const bool inHub = service.value("enabled").toBool();
        if (json) {
            rows.append(QJsonObject{{"id", id}, {"name", name}, {"enabled", enabled}, {"inHub", inHub},
                                   {"custom", service.value("custom").toBool()},
                                   {"engine", id == "youtube" ? "native" : "wpe"}});
        } else {
            out << (enabled ? "app" : inHub ? "hub" : "off") << '\t' << id << '\t' << name << '\n';
        }
    }
    if (json) out << QJsonDocument(rows).toJson(QJsonDocument::Compact) << '\n';
    return 0;
}
