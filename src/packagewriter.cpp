#include "packagewriter.h"

#include "age.h"
#include "pathrewrite.h"
#include "secret.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>
#include <QStorageInfo>

#include <archive.h>
#include <archive_entry.h>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <future>
#include <memory>

namespace PackageWriter {
namespace {

const auto tr = [](const char *text) { return QCoreApplication::translate("PackageWriter", text); };

// Why a write to the package's folder failed, in words the user can act on. Asked before the
// half-written part is removed, so the space it took still counts against the drive.
QString writeFailure(const QString &folder)
{
    const QStorageInfo storage(folder);
    // One byte, flushed to the drive itself: the error it meets says what's wrong.
    // A new file with a name no one could have put a link at first, so it never writes elsewhere.
    const QByteArray probe = QFile::encodeName(QDir(folder).filePath(
        QStringLiteral(".omamove-probe-%1").arg(QRandomGenerator::system()->generate64(), 16, 16, QChar('0'))));
    int error = 0;
    const int fd = ::open(probe.constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        error = errno;
    } else {
        if (::write(fd, "x", 1) != 1 || ::fsync(fd) != 0)
            error = errno;
        ::close(fd);
        ::unlink(probe.constData());
    }
    if (error == ENOSPC || (storage.isValid() && storage.isReady() && storage.bytesAvailable() < 16 * 1024 * 1024))
        return tr("The drive is full. Free some space on it or pick another drive, then go back to the list and pack again.");
    if (error == EIO || error == ENODEV || error == ENXIO || error == EROFS)
        return tr("The drive stopped answering; it may have been unplugged. Plug it back in, then go back to the list and pack again: it carries on from the last checked part.");
    return tr("Could not write to %1.").arg(folder);
}

constexpr qint64 SmallFile = 64 * 1024 * 1024;  // read whole first, so a change can be read again
constexpr qint64 Block = 4 * 1024 * 1024;
constexpr qint64 HeaderAllowance = 1536;      // a tar header with its PAX records

using ArchivePtr = std::unique_ptr<struct archive, int (*)(struct archive *)>;
using EntryPtr = std::unique_ptr<struct archive_entry, void (*)(struct archive_entry *)>;

struct Paths {
    QString base;  // <folder>/<name>.omamove, the index
    QString work;  // the checkpoint's folder, on this computer
    QString part(qint64 n) const { return base + QStringLiteral(".%1").arg(n, 3, 10, QChar('0')); }
    QString progress() const { return work + QStringLiteral("/progress"); }
    QString files() const { return work + QStringLiteral("/files"); }
    QString records() const { return work + QStringLiteral("/records"); }
    QString key() const { return base + QStringLiteral(".key"); }
};

// The checkpoint lists every path packed, with its checksum: unencrypted, it would tell anyone
// holding the drive what an encrypted package holds, and a drive keeps what was deleted. So it
// stays in the home folder, readable by its owner only, keyed by where the package goes.
Paths pathsFor(const QString &folder, const QString &name, const QString &home)
{
    const QString base = QDir(folder).filePath(name + QStringLiteral(".omamove"));
    const QByteArray key = QCryptographicHash::hash(QFileInfo(base).absoluteFilePath().toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
    return {base, home + QStringLiteral("/.local/state/omamove/packing/") + QString::fromLatin1(key)};
}

bool makePrivateFolder(const QString &path)
{
    if (!QDir().mkpath(path))
        return false;
    for (QString at = path; at.contains(QLatin1String("/.local/state/omamove")); at = QFileInfo(at).path())
        QFile::setPermissions(at, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    return true;
}

struct Stat {
    bool ok = false, link = false, regular = false;
    qint64 size = 0, mtime = 0, mtimeNs = 0;
    int mode = 0;
};

Stat lstatOf(const QString &path)
{
    struct stat st {};
    Stat s;
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0)
        return s;
    s.ok = true;
    s.link = S_ISLNK(st.st_mode);
    s.regular = S_ISREG(st.st_mode);
    s.size = st.st_size;
    s.mtime = st.st_mtim.tv_sec;
    s.mtimeNs = st.st_mtim.tv_nsec;
    s.mode = int(st.st_mode & 07777);
    return s;
}

bool same(const Stat &a, const Stat &b)
{
    return a.ok && b.ok && a.size == b.size && a.mtime == b.mtime && a.mtimeNs == b.mtimeNs;
}

bool saveJson(const QString &path, const QJsonObject &object)
{
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    return file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(object).toJson(QJsonDocument::Compact)) >= 0
        && file.commit();
}

QJsonObject loadJson(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
}

// Flushes a finished file to the drive and drops it from the page cache, so
// reading it back reads the drive rather than memory.
bool syncAndForget(QFile &file)
{
    if (!file.flush() || ::fsync(file.handle()) != 0)
        return false;
    ::posix_fadvise(file.handle(), 0, 0, POSIX_FADV_DONTNEED);
    return true;
}

QByteArray sha256Of(const QString &path)
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
        return {};
    return hash.result().toHex();
}

// Where a part's bytes go: to the drive, hashed on the way, through age
// first when the package is encrypted.
struct Sink {
    QFile file;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    std::unique_ptr<Age::Encrypter> age;

    bool open(const QString &path, const QString &recipient, QIODevice::OpenMode mode)
    {
        file.setFileName(path);
        if (!file.open(mode))
            return false;
        if (!recipient.isEmpty())
            age = std::make_unique<Age::Encrypter>(recipient, [this](const QByteArray &bytes) { return store(bytes); });
        return true;
    }
    bool store(QByteArrayView bytes)
    {
        hash.addData(bytes);
        return file.write(bytes.constData(), bytes.size()) == bytes.size();
    }
    // After the archive is closed: age's last bytes, then the drive.
    bool finish() { return (!age || age->finish()) && syncAndForget(file); }
};

la_ssize_t sinkWrite(struct archive *, void *context, const void *data, size_t size)
{
    auto *sink = static_cast<Sink *>(context);
    const char *bytes = static_cast<const char *>(data);
    const bool written = sink->age ? sink->age->write(bytes, qint64(size)) : sink->store(QByteArrayView(bytes, qsizetype(size)));
    return written ? la_ssize_t(size) : -1;
}

// Where a part is read back from, hashed on the way.
struct Source {
    QFile file;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    QByteArray buffer;
};

la_ssize_t sourceRead(struct archive *, void *context, const void **data)
{
    auto *source = static_cast<Source *>(context);
    source->buffer.resize(Block);
    const qint64 read = source->file.read(source->buffer.data(), Block);
    if (read < 0)
        return -1;
    source->hash.addData(QByteArrayView(source->buffer.constData(), qsizetype(read)));
    *data = source->buffer.constData();
    return la_ssize_t(read);
}

bool ok(int status) { return status >= ARCHIVE_WARN; }

ArchivePtr openWriter(Sink *sink)
{
    ArchivePtr a(archive_write_new(), archive_write_free);
    if (!ok(archive_write_set_format_pax_restricted(a.get())) || !ok(archive_write_add_filter_zstd(a.get()))
        || !ok(archive_write_set_options(a.get(), "zstd:compression-level=3,zstd:threads=0"))
        || !ok(archive_write_set_bytes_in_last_block(a.get(), 1))
        || !ok(archive_write_open2(a.get(), sink, nullptr, sinkWrite, nullptr, nullptr)))
        return {nullptr, archive_write_free};
    return a;
}

bool writeHeader(struct archive *a, const QString &name, const Stat &st, qint64 size, const QString &linkTarget = {})
{
    EntryPtr entry(archive_entry_new(), archive_entry_free);
    archive_entry_set_pathname_utf8(entry.get(), name.toUtf8().constData());
    if (linkTarget.isNull()) {
        archive_entry_set_filetype(entry.get(), AE_IFREG);
        archive_entry_set_size(entry.get(), size);
    } else {
        archive_entry_set_filetype(entry.get(), AE_IFLNK);
        archive_entry_set_symlink_utf8(entry.get(), linkTarget.toUtf8().constData());
    }
    archive_entry_set_perm(entry.get(), mode_t(st.mode));
    archive_entry_set_mtime(entry.get(), st.mtime, long(st.mtimeNs));
    return ok(archive_write_header(a, entry.get()));
}

bool writeData(struct archive *a, const char *data, qint64 size)
{
    return size == 0 || archive_write_data(a, data, size_t(size)) == la_ssize_t(size);
}

// A small file is read whole, read again if it changed meanwhile, and given
// up on if it changes again (§11a). Returns false only when it can't be read.
bool readSmall(const QString &path, QByteArray *data, Stat *st, bool *changed)
{
    for (int attempt = 0; attempt < 2; ++attempt) {
        const Stat before = lstatOf(path);
        QFile file(path);
        if (!before.ok || !file.open(QIODevice::ReadOnly))
            return false;
        *data = file.readAll();
        *st = lstatOf(path);
        if (same(before, *st) && data->size() == st->size) {
            *changed = false;
            return true;
        }
    }
    *changed = true;
    return true;
}

struct Planned {
    int item = 0;
    QString path;
    qint64 size = 0;
};

struct State {
    QJsonArray items;
    qint64 next = 0;    // the next file in the plan
    qint64 offset = 0;  // how far into a file stored in pieces
    QJsonObject big;    // that file's size and time when its first piece was read
    QJsonArray parts;
    qint64 recordsSize = 0;
    qint64 done = 0;
    QStringList skipped, changed;
    QString recipient;  // the package's public key when it's encrypted; the private key is never here
};

QJsonObject toJson(const State &s)
{
    return {{"formatVersion", FormatVersion}, {"items", s.items}, {"next", s.next}, {"offset", s.offset},
            {"big", s.big}, {"parts", s.parts}, {"recordsSize", s.recordsSize}, {"done", s.done},
            {"skipped", QJsonArray::fromStringList(s.skipped)}, {"changed", QJsonArray::fromStringList(s.changed)},
            {"recipient", s.recipient}};
}

QStringList toStrings(const QJsonValue &value)
{
    QStringList out;
    for (const QJsonValue &item : value.toArray())
        out << item.toString();
    return out;
}

State stateFrom(const QJsonObject &o)
{
    State s;
    s.items = o.value("items").toArray();
    s.next = o.value("next").toInteger();
    s.offset = o.value("offset").toInteger();
    s.big = o.value("big").toObject();
    s.parts = o.value("parts").toArray();
    s.recordsSize = o.value("recordsSize").toInteger();
    s.done = o.value("done").toInteger();
    s.skipped = toStrings(o.value("skipped"));
    s.changed = toStrings(o.value("changed"));
    s.recipient = o.value("recipient").toString();
    return s;
}

QJsonObject itemJson(const Scanner::Item &item)
{
    QJsonObject json{{"id", item.id}, {"group", item.group}, {"app", item.app}, {"label", item.label},
                     {"travel", item.travel}, {"hardware", item.hardware}, {"rewrite", item.rewrite}};
    if (item.differs >= 0)
        json.insert("differs", item.differs);
    if (!item.needs.isEmpty())
        json.insert("needs", QJsonArray::fromStringList(item.needs));
    if (!item.hint.isEmpty())
        json.insert("hint", item.hint);
    return json;
}

QList<Planned> loadPlan(const QString &path)
{
    QList<Planned> plan;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return plan;
    while (!file.atEnd()) {
        const QJsonArray line = QJsonDocument::fromJson(file.readLine()).array();
        if (line.size() == 3)
            plan << Planned{line[0].toInt(), line[1].toString(), line[2].toInteger()};
    }
    return plan;
}

// Reads a finished part back from the drive: its bytes must hash as written,
// and every member must hash as recorded.
bool verifyPart(const QString &path, const QByteArray &rawSha256, const QHash<QString, QByteArray> &members,
                bool encrypted)
{
    // An encrypted part can't be opened without the private key, which a
    // resumed pack doesn't have. Its bytes as read back must match what age
    // wrote, and age's checks catch any change when it's restored.
    if (encrypted)
        return sha256Of(path) == rawSha256;
    Source source;
    source.file.setFileName(path);
    if (!source.file.open(QIODevice::ReadOnly))
        return false;
    ArchivePtr a(archive_read_new(), archive_read_free);
    archive_read_support_filter_zstd(a.get());
    archive_read_support_format_tar(a.get());
    if (!ok(archive_read_open2(a.get(), &source, nullptr, sourceRead, nullptr, nullptr)))
        return false;
    int seen = 0;
    struct archive_entry *entry = nullptr;
    QByteArray buffer(Block, Qt::Uninitialized);
    for (int status; (status = archive_read_next_header(a.get(), &entry)) != ARCHIVE_EOF;) {
        if (!ok(status))
            return false;
        const QString name = QString::fromUtf8(archive_entry_pathname_utf8(entry));
        QCryptographicHash hash(QCryptographicHash::Sha256);
        for (la_ssize_t n; (n = archive_read_data(a.get(), buffer.data(), size_t(buffer.size()))) != 0;) {
            if (n < 0)
                return false;
            hash.addData(QByteArrayView(buffer.constData(), qsizetype(n)));
        }
        if (members.value(name) != hash.result().toHex())
            return false;
        ++seen;
    }
    const void *rest = nullptr;
    while (!source.file.atEnd())  // whatever follows the archive's end must hash too
        sourceRead(nullptr, &source, &rest);
    return seen == members.size() && source.hash.result().toHex() == rawSha256;
}

QString pieceName(const QString &name, qint64 piece)
{
    return name + QStringLiteral(".omamove-piece-%1").arg(piece, 4, 10, QChar('0'));
}

}

Result pack(const QList<Scanner::Item> &items, const Options &options)
{
    Result result;
    const Paths paths = pathsFor(options.folder, options.name, options.home);
    const qint64 chunk = options.partSize - options.partSize / 16;  // a piece, leaving room for headers
    State state;

    if (QFileInfo::exists(paths.progress())) {
        const QJsonObject saved = loadJson(paths.progress());
        if (saved.value("formatVersion").toInt() != FormatVersion) {
            result.error = tr("The unfinished package's checkpoint can't be read. Start the package again.");
            return result;
        }
        state = stateFrom(saved);
        for (qsizetype i = 0; i < state.parts.size(); ++i) {
            if (sha256Of(paths.part(i + 1)) != state.parts[i].toObject().value("sha256").toString().toLatin1()) {
                result.error = tr("Part %1 has changed since it was written. Start the package again.").arg(i + 1);
                return result;
            }
        }
        for (qint64 n = state.parts.size() + 1; QFileInfo::exists(paths.part(n)); ++n)
            QFile::remove(paths.part(n));
        QFile::resize(paths.records(), state.recordsSize);
    } else {
        if (QFileInfo::exists(paths.base) || QFileInfo::exists(paths.part(1)) || QFileInfo::exists(paths.key())) {
            result.error = tr("A package named %1 is already in this folder.").arg(options.name);
            return result;
        }
        QSaveFile list(paths.files());
        list.setDirectWriteFallback(false);
        if (!makePrivateFolder(paths.work)) {
            result.error = writeFailure(paths.work);
            return result;
        }
        if (!QDir().mkpath(options.folder) || !list.open(QIODevice::WriteOnly)) {
            result.error = writeFailure(options.folder);
            return result;
        }
        if (!options.password.isEmpty()) {
            // The package's own key, locked with the password; only the public half stays in memory.
            Age::Key key = Age::generate(&result.error);
            const bool locked = !key.recipient.isEmpty() && Age::lock(key.identity, options.password, paths.key(), &result.error);
            wipe(key.identity);
            if (!locked)
                return result;
            state.recipient = key.recipient;
        }
        for (int i = 0; i < items.size(); ++i) {
            state.items.append(itemJson(items[i]));
            Scanner::forEachFile(options.home, items[i], [&](const QString &rel) {
                const Stat st = lstatOf(options.home + '/' + rel);
                const QJsonArray line{i, rel, st.regular ? st.size : 0};
                list.write(QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n');
            });
        }
        QFile records(paths.records());
        if (!list.commit() || !records.open(QIODevice::WriteOnly) || !saveJson(paths.progress(), toJson(state))) {
            result.error = writeFailure(options.folder);
            return result;
        }
    }

    const QList<Planned> plan = loadPlan(paths.files());
    qint64 total = 0;
    for (const Planned &planned : plan)
        total += planned.size;

    int current = -1;
    while (state.next < plan.size()) {
        const qint64 number = state.parts.size() + 1;
        Sink sink;
        ArchivePtr a(nullptr, archive_write_free);
        if (!sink.open(paths.part(number), state.recipient, QIODevice::WriteOnly | QIODevice::NewOnly) || !(a = openWriter(&sink))) {
            result.error = writeFailure(options.folder);
            return result;
        }
        // Drops the part being written; the checkpoint still names the last good one.
        const auto fail = [&](const QString &error) {
            a.reset();
            sink.file.close();
            QFile::remove(sink.file.fileName());
            result.error = error;
            result.status = error.isNull() ? Result::Cancelled : Result::Failed;
            return result;
        };

        QByteArray records;
        QHash<QString, QByteArray> members;
        qint64 used = 0;
        State next = state;  // what the checkpoint says once this part is safe
        const auto record = [&](const Planned &planned, const QString &name, const Stat &st, const QByteArray &sha256,
                                qint64 size, qint64 piece, qint64 pieces, const QString &target,
                                const QByteArray *data = nullptr) {
            QJsonObject member{{"name", name}, {"path", planned.path}, {"item", planned.item}, {"part", number},
                               {"size", size}, {"mode", st.mode}, {"mtime", st.mtime}, {"mtimeNs", st.mtimeNs},
                               {"sha256", QString::fromLatin1(sha256)}};
            if (!target.isNull())
                member.insert("target", target);
            // Which files name the home folder, so a restore under another path
            // can show and rewrite them (§7.4); streamed files are too big to check.
            if (data && PathRewrite::mentions(*data, options.home))
                member.insert("homePath", data->contains('\0') ? "binary" : "text");
            if (pieces > 0) {
                member.insert("piece", piece);
                member.insert("pieces", pieces);
            }
            records += QJsonDocument(member).toJson(QJsonDocument::Compact) + '\n';
            members.insert(name, sha256);
        };

        while (next.next < plan.size()) {
            const Planned &planned = plan[next.next];
            if (planned.item != current && options.working)
                options.working(state.items[current = planned.item].toObject());
            const QString source = options.home + '/' + planned.path;
            const QString name = QStringLiteral("files/") + planned.path;
            Stat st = lstatOf(source);

            if (next.offset == 0 && (!st.ok || (!st.link && !st.regular))) {
                next.skipped << planned.path;
                next.done += planned.size;
                ++next.next;
                continue;
            }
            if (st.link) {
                if (used > 0 && used + HeaderAllowance > options.partSize)
                    break;
                // The link as written, not resolved: a relative link stays relative.
                char raw[4096];
                const ssize_t length = ::readlink(QFile::encodeName(source).constData(), raw, sizeof raw);
                if (length < 0 || length == ssize_t(sizeof raw)) {
                    next.skipped << planned.path;
                    ++next.next;
                    continue;
                }
                const QString linkTarget = QFile::decodeName(QByteArray(raw, qsizetype(length)));
                if (!writeHeader(a.get(), name, st, 0, linkTarget))
                    return fail(writeFailure(options.folder));
                record(planned, name, st, QCryptographicHash::hash({}, QCryptographicHash::Sha256).toHex(), 0, 0, 0, linkTarget);
                used += HeaderAllowance;
                ++next.next;
                continue;
            }

            const bool pieces = (next.offset > 0 ? next.big.value("size").toInteger() : st.size) > chunk;
            if (!pieces) {
                const qint64 cost = HeaderAllowance + (st.size + 511) / 512 * 512;
                if (used > 0 && used + cost > options.partSize)
                    break;
                if (st.size <= SmallFile) {
                    QByteArray data;
                    bool changed = false;
                    if (!readSmall(source, &data, &st, &changed)) {
                        next.skipped << planned.path;
                    } else if (changed) {
                        next.changed << planned.path;
                    } else {
                        if (!writeHeader(a.get(), name, st, data.size()) || !writeData(a.get(), data.constData(), data.size()))
                            return fail(writeFailure(options.folder));
                        record(planned, name, st, QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex(),
                               data.size(), 0, 0, {}, &data);
                        used += cost;
                    }
                    next.done += planned.size;
                    ++next.next;
                    if (options.progress && !options.progress(next.done, total))
                        return fail({});
                    continue;
                }
            }

            // Streamed: a big file whole, or one piece of a file bigger than a part.
            qint64 length = st.size;
            qint64 piece = 0, count = 0;
            if (pieces) {
                if (next.offset == 0)
                    next.big = {{"size", st.size}, {"mtime", st.mtime}, {"mtimeNs", st.mtimeNs}};
                const qint64 bigSize = next.big.value("size").toInteger();
                length = qMin(chunk, bigSize - next.offset);
                piece = next.offset / chunk + 1;
                count = (bigSize + chunk - 1) / chunk;
            }
            const qint64 cost = HeaderAllowance + (length + 511) / 512 * 512;
            if (used > 0 && used + cost > options.partSize)
                break;
            QFile file(source);
            if (!file.open(QIODevice::ReadOnly) || !file.seek(next.offset)) {
                next.skipped << planned.path;
                next.done += planned.size - next.offset;
                next.offset = 0;
                ++next.next;
                continue;
            }
            const QString memberName = pieces ? pieceName(name, piece) : name;
            if (!writeHeader(a.get(), memberName, st, length))
                return fail(writeFailure(options.folder));
            // shortcut: a streamed file that changes while read is kept but marked changed, not read
            // again; reading files over 64 MB twice is slow, revisit if that turns out to matter.
            QCryptographicHash hash(QCryptographicHash::Sha256);
            QByteArray buffer;
            for (qint64 left = length; left > 0;) {
                buffer = file.read(qMin(Block, left));
                if (buffer.isEmpty())
                    break;  // it shrank: the archive pads the rest, and the time check below catches it
                // Hash on another core while the compressor takes the same block.
                auto hashing = std::async(std::launch::async, [&] { hash.addData(buffer); });
                const bool written = writeData(a.get(), buffer.constData(), buffer.size());
                hashing.wait();
                if (!written)
                    return fail(writeFailure(options.folder));
                left -= buffer.size();
                next.done += buffer.size();
                if (options.progress && !options.progress(next.done, total))
                    return fail({});
            }
            const Stat after = lstatOf(source);
            const bool changedNow = pieces
                ? !(after.ok && after.size == next.big.value("size").toInteger() && after.mtime == next.big.value("mtime").toInteger()
                    && after.mtimeNs == next.big.value("mtimeNs").toInteger())
                : !same(st, after);
            if (changedNow && !next.changed.contains(planned.path))
                next.changed << planned.path;
            record(planned, memberName, st, hash.result().toHex(), length, piece, count, {});
            used += cost;
            if (pieces && next.offset + length < next.big.value("size").toInteger()) {
                next.offset += length;
            } else {
                next.offset = 0;
                next.big = {};
                ++next.next;
            }
        }

        if (members.isEmpty()) {  // only skipped files were left: no part for them
            fail({});
            if (!saveJson(paths.progress(), toJson(next)))
                return fail(writeFailure(options.folder));
            state = next;
            continue;
        }
        if (archive_write_close(a.get()) != ARCHIVE_OK || !sink.finish())
            return fail(writeFailure(options.folder));
        a.reset();
        sink.file.close();
        const QByteArray rawSha256 = sink.hash.result().toHex();
        if (!verifyPart(paths.part(number), rawSha256, members, !state.recipient.isEmpty()))
            return fail(tr("Part %1 did not read back correctly. The drive may be failing.").arg(number));

        QFile recordFile(paths.records());
        if (!recordFile.open(QIODevice::Append) || recordFile.write(records) != records.size() || !syncAndForget(recordFile))
            return fail(writeFailure(options.folder));
        next.recordsSize = recordFile.size();
        next.parts.append(QJsonObject{{"file", QFileInfo(paths.part(number)).fileName()},
                                      {"size", QFileInfo(paths.part(number)).size()},
                                      {"sha256", QString::fromLatin1(rawSha256)}});
        if (!saveJson(paths.progress(), toJson(next)))
            return fail(writeFailure(options.folder));
        state = next;
        if (options.verified)
            options.verified(int(number));
    }

    // Everything is in the parts: write the index last, then the README.
    QJsonArray members;
    {
        QFile recordFile(paths.records());
        if (!recordFile.open(QIODevice::ReadOnly)) {
            result.error = writeFailure(options.folder);
            return result;
        }
        while (!recordFile.atEnd()) {
            const QJsonObject member = QJsonDocument::fromJson(recordFile.readLine()).object();
            if (!member.isEmpty())
                members.append(member);
        }
    }
    // The permissions of the folders on the way to each member, but for the usual 755: a restore
    // makes ~/.ssh and the like as private as they were.
    QJsonObject folders;
    QSet<QString> seen;
    for (const QJsonValue &member : std::as_const(members)) {
        QString folder = QFileInfo(member.toObject().value("path").toString()).path();
        for (; folder != QLatin1String(".") && !seen.contains(folder); folder = QFileInfo(folder).path()) {
            seen.insert(folder);
            const Stat st = lstatOf(options.home + '/' + folder);
            if (st.ok && !st.link && st.mode != 0755)
                folders.insert(folder, st.mode);
        }
    }
    QJsonObject manifest;
    for (auto it = options.header.begin(); it != options.header.end(); ++it)
        manifest.insert(it.key(), it.value());
    manifest.insert("encrypted", !state.recipient.isEmpty());
    manifest.insert("parts", state.parts);
    manifest.insert("items", state.items);
    manifest.insert("members", members);
    manifest.insert("folders", folders);
    manifest.insert("skipped", QJsonArray::fromStringList(state.skipped));
    manifest.insert("changed", QJsonArray::fromStringList(state.changed));

    const QString indexTemp = paths.base + QStringLiteral(".tmp");
    {
        Sink sink;
        QFile::remove(indexTemp);
        ArchivePtr a(nullptr, archive_write_free);
        bool written = sink.open(indexTemp, state.recipient, QIODevice::WriteOnly) && (a = openWriter(&sink));
        // The format version goes first, so a reader knows the layout before anything else.
        const QByteArray body = QJsonDocument(manifest).toJson(QJsonDocument::Compact);
        const QByteArray json = "{\"formatVersion\":" + QByteArray::number(FormatVersion) + (manifest.isEmpty() ? "" : ",") + body.mid(1);
        QList<QPair<QString, QByteArray>> files{{"manifest.json", json}};
        for (const auto &extra : options.report)
            files << qMakePair(QStringLiteral("report/") + extra.first, extra.second);
        Stat st;
        st.mode = 0644;
        st.mtime = QDateTime::currentSecsSinceEpoch();
        for (const auto &file : files)
            written = written && writeHeader(a.get(), file.first, st, file.second.size())
                && writeData(a.get(), file.second.constData(), file.second.size());
        written = written && archive_write_close(a.get()) == ARCHIVE_OK && sink.finish();
        a.reset();
        sink.file.close();
        QSaveFile readmeFile(QDir(options.folder).filePath("README.txt"));
        readmeFile.setDirectWriteFallback(false);
        written = written && readmeFile.open(QIODevice::WriteOnly) && readmeFile.write(readme(options.name, !state.recipient.isEmpty()).toUtf8()) >= 0
            && readmeFile.commit();
        if (!written || !QFile::rename(indexTemp, paths.base)) {
            QFile::remove(indexTemp);
            result.error = writeFailure(options.folder);
            return result;
        }
    }
    QFile::remove(paths.progress());
    QFile::remove(paths.files());
    QFile::remove(paths.records());
    QDir().rmdir(paths.work);

    result.status = Result::Done;
    result.parts = int(state.parts.size());
    result.skipped = state.skipped;
    result.changed = state.changed;
    return result;
}

QStringList unfinished(const QString &folder, const QString &name, const QString &home)
{
    QStringList ids;
    for (const QJsonValue &item : loadJson(pathsFor(folder, name, home).progress()).value("items").toArray())
        ids << item.toObject().value("id").toString();
    return ids;
}

void discard(const QString &folder, const QString &name, const QString &home)
{
    const Paths paths = pathsFor(folder, name, home);
    for (qint64 n = 1; QFileInfo::exists(paths.part(n)); ++n)
        QFile::remove(paths.part(n));
    for (const QString &path : {paths.progress(), paths.files(), paths.records(), paths.key(), paths.base + QStringLiteral(".tmp")})
        QFile::remove(path);
    // Omamove 0.2.1 and older kept the checkpoint on the drive, beside the parts.
    for (const char *old : {".progress", ".files", ".records"})
        QFile::remove(paths.base + QLatin1String(old));
    QDir().rmdir(paths.work);
}

bool hasRoomFor(const QString &folder, qint64 bytes)
{
    // Worst case nothing compresses; keep a little over for headers and the index.
    return QStorageInfo(folder).bytesAvailable() >= bytes + bytes / 100 + 64 * 1024 * 1024;
}

double measureWriteSpeed(const QString &folder)
{
    // Random bytes, so a compressing filesystem can't flatter the drive.
    QByteArray block(1024 * 1024, Qt::Uninitialized);
    QRandomGenerator::global()->fillRange(reinterpret_cast<quint32 *>(block.data()), block.size() / 4);
    QFile file(QDir(folder).filePath(QStringLiteral(".omamove-speed-test")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return 0;
    QElapsedTimer timer;
    timer.start();
    bool written = true;
    for (int i = 0; i < 64 && written; ++i)
        written = file.write(block) == block.size();
    written = written && file.flush() && ::fsync(file.handle()) == 0;
    const qint64 elapsed = qMax<qint64>(1, timer.nsecsElapsed());
    file.close();
    file.remove();
    return written ? 64.0 * block.size() * 1e9 / double(elapsed) : 0;
}

QString readme(const QString &name, bool encrypted)
{
    if (!encrypted)
        return QStringLiteral(
                   "This is an Omamove package: your files and settings from an Omarchy computer.\n"
                   "\n"
                   "To restore it, install Omamove on the new computer and open %1.omamove.\n"
                   "\n"
                   "To get the files back by hand, without Omamove, run these commands in this\n"
                   "folder. They need zstd and tar, which every Omarchy install has.\n"
                   "\n"
                   "    mkdir restored && cd restored\n"
                   "    for p in ../%1.omamove.[0-9][0-9][0-9]; do zstd -dc -- \"$p\" | tar -x; done\n"
                   "    find files -name '*.omamove-piece-0001' -print0 | while IFS= read -r -d '' first; do\n"
                   "      f=${first%.omamove-piece-0001}; cat -- \"$f\".omamove-piece-* > \"$f\" && touch -r \"$first\" -- \"$f\" && rm -- \"$f\".omamove-piece-*\n"
                   "    done\n"
                   "\n"
                   "Your files are then in restored/files, laid out as they were in your home folder.\n"
                   "The list of everything in the package, with checksums, is in %1.omamove:\n"
                   "\n"
                   "    zstd -dc %1.omamove | tar -xO manifest.json\n")
            .arg(name);
    return QStringLiteral(
               "This is an encrypted Omamove package: your files and settings from an Omarchy\n"
               "computer. Nothing in it can be read without its password.\n"
               "\n"
               "To restore it, install Omamove on the new computer and open %1.omamove.\n"
               "\n"
               "To get the files back by hand, without Omamove, run these commands in this\n"
               "folder. They need age (omarchy-pkg-add age), zstd and tar. The second asks for\n"
               "the password; the unlocked key is kept in memory only, readable by you alone,\n"
               "and the last command removes it.\n"
               "\n"
               "    key=$(mktemp -p \"${XDG_RUNTIME_DIR:-/dev/shm}\")\n"
               "    age -d %1.omamove.key > \"$key\"\n"
               "    mkdir restored && cd restored\n"
               "    for p in ../%1.omamove.[0-9][0-9][0-9]; do age -d -i \"$key\" -- \"$p\" | zstd -dc | tar -x; done\n"
               "    find files -name '*.omamove-piece-0001' -print0 | while IFS= read -r -d '' first; do\n"
               "      f=${first%.omamove-piece-0001}; cat -- \"$f\".omamove-piece-* > \"$f\" && touch -r \"$first\" -- \"$f\" && rm -- \"$f\".omamove-piece-*\n"
               "    done\n"
               "    rm -f -- \"$key\"\n"
               "\n"
               "Your files are then in restored/files, laid out as they were in your home folder.\n")
        .arg(name);
}

}
