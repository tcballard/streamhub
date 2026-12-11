#include "cookiereader.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryFile>

#include <openssl/evp.h>
#include <sqlite3.h>

#ifdef OMARCHY_HAS_LIBSECRET
#undef signals
#include <libsecret/secret.h>
#endif

namespace {

QByteArray lookupChromeSecret(const QString &appName) {
#ifdef OMARCHY_HAS_LIBSECRET
    static const SecretSchema kChromeSchema = {
        "chrome_libsecret_os_crypt_password_v2",
        SECRET_SCHEMA_NONE,
        {
            {"application", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING},
        },
        0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    };

    GError *err = nullptr;
    gchar *pw = secret_password_lookup_sync(
        &kChromeSchema, nullptr, &err,
        "application", appName.toUtf8().constData(),
        nullptr);
    if (err) {
        g_error_free(err);
        err = nullptr;
    }
    if (pw) {
        QByteArray res(pw);
        secret_password_free(pw);
        return res;
    }
#else
    Q_UNUSED(appName);
#endif
    return QByteArrayLiteral("peanuts");
}

QByteArray deriveChromeKey(const QByteArray &password) {
    QByteArray key(16, 0);
    const char *salt = "saltysalt";
    PKCS5_PBKDF2_HMAC_SHA1(password.constData(), password.size(),
                           reinterpret_cast<const unsigned char *>(salt), 9,
                           1, 16, reinterpret_cast<unsigned char *>(key.data()));
    return key;
}

QString decryptChromeValue(const QByteArray &enc, const QByteArray &key, int metaVersion) {
    if (enc.size() <= 3 || (!enc.startsWith("v11") && !enc.startsWith("v10")))
        return QString::fromUtf8(enc);

    const QByteArray cipher = enc.mid(3);
    const QByteArray iv(16, ' ');

    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx)
        return {};

    QByteArray plain(cipher.size() + 16, 0);
    int outLen1 = 0, outLen2 = 0;
    bool ok = EVP_DecryptInit_ex(ctx, EVP_aes_128_cbc(), nullptr,
                                 reinterpret_cast<const unsigned char *>(key.constData()),
                                 reinterpret_cast<const unsigned char *>(iv.constData())) == 1
              && EVP_DecryptUpdate(ctx,
                                   reinterpret_cast<unsigned char *>(plain.data()), &outLen1,
                                   reinterpret_cast<const unsigned char *>(cipher.constData()), cipher.size()) == 1
              && EVP_DecryptFinal_ex(ctx,
                                     reinterpret_cast<unsigned char *>(plain.data()) + outLen1, &outLen2) == 1;
    EVP_CIPHER_CTX_free(ctx);
    if (!ok)
        return {};

    plain.resize(outLen1 + outLen2);
    // Chromium >= 130 (meta_version >= 24) prefixes decrypted cookie values with a 32-byte SHA-256 domain hash.
    if (metaVersion >= 24 && plain.size() > 32)
        plain = plain.mid(32);

    return QString::fromUtf8(plain);
}

YouTubeAuth readChromiumCookies(const QString &dbPath, const QString &appName) {
    YouTubeAuth auth;
    if (!QFileInfo::exists(dbPath))
        return auth;

    QTemporaryFile tmp;
    tmp.setAutoRemove(true);
    if (!tmp.open())
        return auth;
    const QString tmpPath = tmp.fileName();
    tmp.close();
    QFile::remove(tmpPath);
    if (!QFile::copy(dbPath, tmpPath))
        return auth;

    sqlite3 *db = nullptr;
    if (sqlite3_open_v2(tmpPath.toUtf8().constData(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return auth;
    }

    int metaVersion = 0;
    {
        sqlite3_stmt *stmt = nullptr;
        if (sqlite3_prepare_v2(db, "SELECT value FROM meta WHERE key='version'", -1, &stmt, nullptr) == SQLITE_OK) {
            if (sqlite3_step(stmt) == SQLITE_ROW)
                metaVersion = sqlite3_column_int(stmt, 0);
            sqlite3_finalize(stmt);
        }
    }

    const QByteArray key = deriveChromeKey(lookupChromeSecret(appName));
    const QByteArray fallbackKey = deriveChromeKey(QByteArrayLiteral("peanuts"));

    QStringList pairs;
    sqlite3_stmt *stmt = nullptr;
    const char *sql =
        "SELECT name, value, encrypted_value FROM cookies "
        "WHERE host_key LIKE '%youtube.com' OR host_key LIKE '%.youtube.com'";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const QString name = QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0)));
            QString val = QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 1)));
            if (val.isEmpty()) {
                const void *blob = sqlite3_column_blob(stmt, 2);
                const int len = sqlite3_column_bytes(stmt, 2);
                if (blob && len > 0) {
                    const QByteArray enc(static_cast<const char *>(blob), len);
                    val = decryptChromeValue(enc, enc.startsWith("v10") ? fallbackKey : key, metaVersion);
                }
            }
            if (!name.isEmpty() && !val.isEmpty()) {
                pairs << (name + "=" + val);
                if (name == "SAPISID" || (auth.sapisid.isEmpty() && name == "__Secure-3PAPISID"))
                    auth.sapisid = val;
            }
        }
        sqlite3_finalize(stmt);
    }

    sqlite3_close(db);
    auth.cookieHeader = pairs.join("; ");
    return auth;
}

YouTubeAuth readFirefoxCookies() {
    YouTubeAuth auth;
    const QDir ffDir(QDir::homePath() + "/.mozilla/firefox");
    if (!ffDir.exists())
        return auth;

    QString bestDb;
    QDateTime bestMtime;
    for (const QFileInfo &entry : ffDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QFileInfo db(entry.absoluteFilePath() + "/cookies.sqlite");
        if (db.exists() && (!bestMtime.isValid() || db.lastModified() > bestMtime)) {
            bestMtime = db.lastModified();
            bestDb = db.absoluteFilePath();
        }
    }
    if (bestDb.isEmpty())
        return auth;

    QTemporaryFile tmp;
    tmp.setAutoRemove(true);
    if (!tmp.open())
        return auth;
    const QString tmpPath = tmp.fileName();
    tmp.close();
    QFile::remove(tmpPath);
    if (!QFile::copy(bestDb, tmpPath))
        return auth;

    sqlite3 *db = nullptr;
    if (sqlite3_open_v2(tmpPath.toUtf8().constData(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return auth;
    }

    QStringList pairs;
    sqlite3_stmt *stmt = nullptr;
    const char *sql =
        "SELECT name, value FROM moz_cookies "
        "WHERE host LIKE '%youtube.com' OR host LIKE '%.youtube.com'";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const QString name = QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0)));
            const QString val = QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 1)));
            if (!name.isEmpty() && !val.isEmpty()) {
                pairs << (name + "=" + val);
                if (name == "SAPISID" || (auth.sapisid.isEmpty() && name == "__Secure-3PAPISID"))
                    auth.sapisid = val;
            }
        }
        sqlite3_finalize(stmt);
    }

    sqlite3_close(db);
    auth.cookieHeader = pairs.join("; ");
    return auth;
}

} // namespace

YouTubeAuth CookieReader::readYouTubeAuth(const QString &browserSpec) {
    const QString lower = browserSpec.trimmed().toLower();
    if (lower.isEmpty())
        return {};
    if (lower.startsWith("firefox"))
        return readFirefoxCookies();

    const QString cfg = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    if (lower.startsWith("chromium"))
        return readChromiumCookies(cfg + "/chromium/Default/Cookies", QStringLiteral("chromium"));
    if (lower.startsWith("chrome"))
        return readChromiumCookies(cfg + "/google-chrome/Default/Cookies", QStringLiteral("chrome"));
    return {};
}

QString CookieReader::makeSapisidHash(const QString &sapisid, qint64 unixSeconds) {
    const qint64 ts = unixSeconds > 0 ? unixSeconds : QDateTime::currentSecsSinceEpoch();
    const QByteArray payload = QString("%1 %2 https://www.youtube.com").arg(ts).arg(sapisid).toUtf8();
    const QByteArray digest = QCryptographicHash::hash(payload, QCryptographicHash::Sha1).toHex();
    return QString("SAPISIDHASH %1_%2").arg(ts).arg(QString::fromLatin1(digest));
}
