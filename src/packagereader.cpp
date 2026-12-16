#include "packagereader.h"

#include "age.h"
#include "pathsafety.h"
#include "secret.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QVersionNumber>

#include <archive.h>
#include <archive_entry.h>

#include <memory>

namespace {

const auto tr = [](const char *text) { return QCoreApplication::translate("PackageReader", text); };
using ArchivePtr = std::unique_ptr<struct archive, int (*)(struct archive *)>;

// A part or the index, open for reading: straight from the file, or through
// age with the package's key.
struct Opened {
    std::unique_ptr<Age::Decrypter> age;
    QByteArray buffer;
    ArchivePtr a{nullptr, archive_read_free};
    struct archive *get() const { return a.get(); }
    explicit operator bool() const { return bool(a); }
};

la_ssize_t decryptedRead(struct archive *, void *context, const void **data)
{
    auto *opened = static_cast<Opened *>(context);
    const qint64 n = opened->age->read(opened->buffer.data(), opened->buffer.size());
    *data = opened->buffer.constData();
    return n;
}

// A part's file, beside the index. A name in the index that leaves the folder, or a link, is
// none: the index could otherwise have Omamove read, measure and checksum any file.
QString partFile(const QString &folder, const QJsonObject &part)
{
    const QString name = part.value("file").toString();
    if (!PathSafety::isSafeRelative(name) || name.contains('/'))
        return {};
    const QString path = QDir(folder).filePath(name);
    return QFileInfo(path).isSymLink() ? QString() : path;
}

// The most the index's own files (its list and reports) may hold. A home of a million files
// lists in a few hundred MB; a header claiming more is a damaged or crafted package.
constexpr qint64 IndexLimit = qint64(1) << 30;

std::unique_ptr<Opened> openArchive(const QString &path, const QByteArray &identity)
{
    auto opened = std::make_unique<Opened>();
    if (path.isEmpty())
        return opened;  // libarchive would read standard input
    opened->a.reset(archive_read_new());
    archive_read_support_filter_zstd(opened->get());
    archive_read_support_format_tar(opened->get());
    bool ok;
    if (identity.isEmpty()) {
        ok = archive_read_open_filename(opened->get(), QFile::encodeName(path).constData(), 1 << 20) == ARCHIVE_OK;
    } else {
        opened->age = std::make_unique<Age::Decrypter>(path, identity);
        opened->buffer.resize(1 << 20);
        ok = archive_read_open2(opened->get(), opened.get(), nullptr, decryptedRead, nullptr, nullptr) == ARCHIVE_OK;
    }
    if (!ok)
        opened->a.reset();
    return opened;
}

}

namespace PackageReader {

Package open(const QString &path, const QByteArray &identity)
{
    Package package;
    const QFileInfo info(path);
    package.folder = info.absolutePath();
    package.name = info.fileName().endsWith(QLatin1String(".omamove")) ? info.fileName().chopped(8) : info.fileName();
    package.encrypted = Age::isEncrypted(path);
    if (package.encrypted && identity.isEmpty()) {
        package.error = tr("This package is encrypted. Its password opens it.");
        return package;
    }
    if (package.encrypted)
        package.identity = identity;

    const auto opened = openArchive(path, package.identity);
    struct archive *a = opened->get();
    struct archive_entry *entry = nullptr;
    QByteArray manifest;
    qint64 held = 0;
    while (a && archive_read_next_header(a, &entry) == ARCHIVE_OK) {
        const QString name = QString::fromUtf8(archive_entry_pathname_utf8(entry));
        if (name != QLatin1String("manifest.json") && !name.startsWith(QLatin1String("report/")))
            continue;  // libarchive skips what isn't read
        const qint64 size = archive_entry_size(entry);
        if (size < 0 || size > IndexLimit - held) {
            manifest.clear();
            break;
        }
        held += size;
        QByteArray data(size, Qt::Uninitialized);
        if (archive_read_data(a, data.data(), data.size()) != data.size())
            break;
        if (name == QLatin1String("manifest.json"))
            manifest = data;
        else if (name.startsWith(QLatin1String("report/")))
            package.report << qMakePair(name.mid(7), data);
    }
    package.manifest = QJsonDocument::fromJson(manifest).object();
    if (package.manifest.isEmpty()) {
        package.error = tr("This isn't an Omamove package, or it is damaged.");
        return package;
    }
    if (package.manifest.value("formatVersion").toInt() != 1) {
        package.error = tr("This package was made by a newer Omamove. Update Omamove to open it.");
        return package;
    }
    if (package.manifest.value("encrypted").toBool() != package.encrypted) {
        package.error = tr("This isn't an Omamove package, or it is damaged.");
        return package;
    }
    const QJsonArray parts = package.manifest.value("parts").toArray();
    for (int i = 0; i < parts.size(); ++i) {
        const QJsonObject part = parts[i].toObject();
        const QString name = partFile(package.folder, part);
        if (name.isEmpty()) {
            package.error = tr("This isn't an Omamove package, or it is damaged.");
            return package;
        }
        const QFileInfo file(name);
        if (!file.isFile()) {
            package.error = tr("Part %1 is missing. Put every part in the folder with %2.")
                                .arg(i + 1).arg(info.fileName());
            return package;
        }
        if (file.size() != part.value("size").toInteger()) {
            package.error = tr("Part %1 is incomplete or damaged.").arg(i + 1);
            return package;
        }
    }
    return package;
}

Package unlock(const QString &path, const QString &password, bool *wrongPassword)
{
    QString error;
    const QString key = path + QStringLiteral(".key");
    QByteArray identity = Age::unlock(key, password, &error, wrongPassword);
    if (identity.isEmpty()) {
        Package package = open(path);
        package.error = error;
        return package;
    }
    Package package = open(path, identity);
    wipe(identity);  // the package holds it now
    return package;
}

QString verify(const Package &package, const std::function<bool(qint64, qint64)> &progress)
{
    const QJsonArray parts = package.manifest.value("parts").toArray();
    qint64 total = 0, done = 0;
    for (const QJsonValue &part : parts)
        total += part.toObject().value("size").toInteger();
    QByteArray buffer(4 << 20, Qt::Uninitialized);
    for (int i = 0; i < parts.size(); ++i) {
        const QJsonObject part = parts[i].toObject();
        QFile file(partFile(package.folder, part));
        if (!file.open(QIODevice::ReadOnly))
            return tr("Part %1 is missing. Put every part in the folder with %2.").arg(i + 1).arg(package.name + ".omamove");
        QCryptographicHash hash(QCryptographicHash::Sha256);
        for (qint64 n; (n = file.read(buffer.data(), buffer.size())) > 0;) {
            hash.addData(QByteArrayView(buffer.constData(), n));
            done += n;
            if (progress && !progress(done, total))
                return {};
        }
        if (hash.result().toHex() != part.value("sha256").toString().toLatin1())
            return tr("Part %1 is incomplete or damaged.").arg(i + 1);
    }
    return {};
}

VersionFit versionFit(const QString &packed, const QString &here)
{
    const QVersionNumber from = QVersionNumber::fromString(packed), to = QVersionNumber::fromString(here);
    const QVersionNumber oldest(4, 6);
    if (from.isNull() || to.isNull() || from.majorVersion() != 4 || to.majorVersion() != 4 || from < oldest || to < oldest)
        return VersionFit::Refused;
    return QVersionNumber::compare(to, from) < 0 ? VersionFit::OlderHere : VersionFit::Fits;
}

bool forEachMember(const Package &package, const std::function<bool(const QJsonObject &)> &wanted,
                   const std::function<bool(const QJsonObject &, const Read &)> &visit, QString *error)
{
    // Only parts holding something wanted are opened, and only the index's own
    // members are visited: anything else in a part is ignored.
    QHash<QString, QJsonObject> members;
    QSet<int> parts;
    for (const QJsonValue &value : package.manifest.value("members").toArray()) {
        const QJsonObject member = value.toObject();
        if (wanted(member)) {
            members.insert(member.value("name").toString(), member);
            parts.insert(member.value("part").toInt());
        }
    }
    const QJsonArray list = package.manifest.value("parts").toArray();
    for (int number = 1; number <= list.size(); ++number) {
        if (!parts.contains(number))
            continue;
        const auto opened = openArchive(partFile(package.folder, list[number - 1].toObject()), package.identity);
        struct archive *a = opened->get();
        if (!a) {
            *error = tr("Part %1 is incomplete or damaged.").arg(number);
            return false;
        }
        struct archive_entry *entry = nullptr;
        int status;
        while ((status = archive_read_next_header(a, &entry)) == ARCHIVE_OK) {
            const auto it = members.constFind(QString::fromUtf8(archive_entry_pathname_utf8(entry)));
            if (it == members.constEnd() || it->value("part").toInt() != number)
                continue;
            const Read read = [a](char *buffer, qint64 size) -> qint64 {
                const la_ssize_t n = archive_read_data(a, buffer, size_t(size));
                return n < 0 ? -1 : n;
            };
            if (!visit(*it, read))
                return false;
        }
        if (status != ARCHIVE_EOF) {
            *error = tr("Part %1 is incomplete or damaged.").arg(number);
            return false;
        }
    }
    return true;
}

}
