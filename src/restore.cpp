#include "restore.h"

#include "packagewriter.h"
#include "pathrewrite.h"
#include "pathsafety.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <cerrno>
#include <memory>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

const auto tr = [](const char *text, const char *disambiguation = nullptr, int n = -1) {
    return QCoreApplication::translate("Restore", text, disambiguation, n);
};

QByteArray encoded(const QString &path)
{
    return QFile::encodeName(path);
}

bool exists(const QString &path)
{
    struct stat st {};
    return ::lstat(encoded(path).constData(), &st) == 0;
}

QByteArray linkChecksum(const QByteArray &target)
{
    return QCryptographicHash::hash(target, QCryptographicHash::Sha256).toHex();
}

QByteArray readLink(const QString &path)
{
    QByteArray target(4096, Qt::Uninitialized);
    const ssize_t n = ::readlink(encoded(path).constData(), target.data(), size_t(target.size()));
    return n < 0 ? QByteArray() : target.left(n);
}

// What a file holds, to tell later whether it's still what the restore wrote:
// a link's target, or a file's bytes.
QByteArray checksum(const QString &path)
{
    struct stat st {};
    if (::lstat(encoded(path).constData(), &st) != 0)
        return {};
    if (S_ISLNK(st.st_mode))
        return linkChecksum(readLink(path));
    QFile file(path);
    if (!S_ISREG(st.st_mode) || !file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(&file);
    return hash.result().toHex();
}

// Removes a file or link, never a folder.
// Whether a folder on the way to rel is a link, which would carry a removal or a move elsewhere.
bool linkOnTheWay(const QString &home, const QString &rel)
{
    const QString parent = QFileInfo(rel).path();
    return parent != QLatin1String(".") && PathSafety::hasSymlink(home, parent);
}

// Where path really is: its deepest existing folder with every link on the way followed, then
// the rest. A link that looks as if it stays in home can lead out through a link already there.
QString realPath(const QString &path)
{
    QString existing = path, rest;
    while (!QFileInfo(existing).exists() && !QFileInfo(existing).isSymLink() && existing != QLatin1String("/")) {
        rest = QFileInfo(existing).fileName() + (rest.isEmpty() ? QString() : '/' + rest);
        existing = QFileInfo(existing).path();
    }
    const QString real = QFileInfo(existing).canonicalFilePath();
    return rest.isEmpty() ? real : real + '/' + rest;
}

bool removeFile(const QString &path)
{
    return ::unlink(encoded(path).constData()) == 0 || errno == ENOENT;
}

bool moveTo(const QString &from, const QString &to)
{
    QDir().mkpath(QFileInfo(to).absolutePath());
    return ::rename(encoded(from).constData(), encoded(to).constData()) == 0;
}

QString tempFor(const QString &target)
{
    const QFileInfo info(target);
    return info.absolutePath() + QStringLiteral("/.") + info.fileName() + QStringLiteral(".omamove-tmp");
}

// The journal, one line per step: {"dir"} before a folder is made, {"intent"}
// before a file is replaced or added, {"done"} once it is in place, {"dropped"}
// when a write was abandoned and already rolled back.
struct Journal {
    QString folder;
    QFile file;

    QString backup(const QString &rel) const { return folder + QStringLiteral("/backup/") + rel; }

    bool add(const QJsonObject &line)
    {
        return file.write(QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n') > 0 && file.flush();
    }
};

struct Entry {
    explicit Entry(const QString &path = {}, bool backup = false) : path(path), backup(backup) {}
    QString path;
    bool backup = false, done = false, dropped = false;
    QByteArray sha256;
};

// The journal's paths in the order they were first written, and the folders it made.
QList<Entry> readJournal(const QString &folder, QStringList *dirs)
{
    QFile file(folder + QStringLiteral("/journal.jsonl"));
    QList<Entry> entries;
    QHash<QString, int> index;
    if (!file.open(QIODevice::ReadOnly))
        return entries;
    while (!file.atEnd()) {
        const QJsonObject line = QJsonDocument::fromJson(file.readLine()).object();
        // Omamove wrote it, but anything of this user's could have: a path leaving home is ignored.
        if (line.contains("dir")) {
            if (PathSafety::isSafeRelative(line.value("dir").toString()))
                *dirs << line.value("dir").toString();
            continue;
        }
        const QString path = line.value(line.contains("intent") ? "intent" : line.contains("done") ? "done" : "dropped").toString();
        if (!PathSafety::isSafeRelative(path))
            continue;
        if (!index.contains(path)) {
            index.insert(path, int(entries.size()));
            entries << Entry(path);
        }
        Entry &entry = entries[index.value(path)];
        if (line.contains("intent")) {
            entry = Entry(path);
            entry.backup = line.value("backup").toBool();
        } else if (line.contains("done")) {
            entry.done = true;
            entry.sha256 = line.value("sha256").toString().toLatin1();
        } else {
            entry.dropped = true;
        }
    }
    return entries;
}

// Undoes a write that never finished: whatever is at the path now came from the
// restore, since the file that was there had already moved to the backup.
void rollBack(const QString &home, const QString &journal, const Entry &entry)
{
    const QString target = home + '/' + entry.path, backup = journal + QStringLiteral("/backup/") + entry.path;
    if (linkOnTheWay(home, entry.path))
        return;  // it would act outside where the restore wrote
    removeFile(tempFor(target));
    removeFile(target);
    if (entry.backup && exists(backup))
        moveTo(backup, target);
}

struct ItemInfo {
    bool personal = false;
    bool secret = false;
};

QHash<int, ItemInfo> chosenItems(const PackageReader::Package &package, const QStringList &ids)
{
    QHash<int, ItemInfo> chosen;
    const QJsonArray items = package.manifest.value("items").toArray();
    for (int i = 0; i < items.size(); ++i) {
        const QJsonObject item = items[i].toObject();
        if (ids.contains(item.value("id").toString()))
            chosen.insert(i, {item.value("group").toString() == QLatin1String("personal"),
                              item.value("travel").toString() == QLatin1String("secret")});
    }
    return chosen;
}

// Where a member goes in the new home: folders named after the old home are
// renamed, except in personal files, which are never changed (§7.4).
QString targetOf(const QJsonObject &member, const ItemInfo &item, const QString &from, const QString &to)
{
    const QString path = member.value("path").toString();
    return item.personal || from == to ? path : PathRewrite::renamePath(path, from, to);
}

bool rewrites(const QJsonObject &member, const ItemInfo &item, const QString &from, const QString &to)
{
    // Packing only marks files it read whole, 64 MB at most; a bigger one, or one in pieces, is a
    // crafted index, and rewriting it would hold all of it in memory.
    return !item.personal && from != to && member.value("homePath").toString() == QLatin1String("text")
        && !member.contains("pieces") && member.value("size").toInteger() <= 64 * 1024 * 1024;
}

// A file a fresh install put there: Omarchy's copy of a setting, the new user's
// starting files, or the ~/.XCompose Omarchy's installer writes.
bool isDefault(const QString &rel, const Restore::Options &options)
{
    // Made by a fresh install's first login rather than copied from Omarchy's
    // defaults: the empty login keyring and Omarchy's default apps.
    static const QStringList firstLogin{QStringLiteral(".XCompose"), QStringLiteral(".config/mimeapps.list"),
                                        QStringLiteral(".local/share/keyrings/Default_keyring.keyring"),
                                        QStringLiteral(".local/share/keyrings/default")};
    return (rel.startsWith(QLatin1String(".config/")) && exists(options.omarchyConfig + '/' + rel.mid(8)))
        || (!options.skel.isEmpty() && exists(options.skel + '/' + rel)) || firstLogin.contains(rel);
}

// Where a packed link will point, with the old home's path made the new one's.
QString linkFor(const QJsonObject &member, const ItemInfo &item, const QString &from, const QString &home)
{
    const QString link = member.value("target").toString();
    return !item.personal && from != home && PathRewrite::mentions(link.toUtf8(), from)
        ? QString::fromUtf8(PathRewrite::rewrite(link.toUtf8(), from, home)) : link;
}

bool staysInHome(const QString &target, const QString &pointsTo, const QString &home)
{
    const QString resolved = QDir::cleanPath(QDir::isAbsolutePath(pointsTo) ? pointsTo : QFileInfo(target).absolutePath() + '/' + pointsTo);
    return PathSafety::isBeneath(resolved, home) && PathSafety::isBeneath(realPath(resolved), realPath(home));
}

void setTimes(int fd, const QJsonObject &member)
{
    const struct timespec times[2] = {{0, UTIME_OMIT},
                                      {time_t(member.value("mtime").toInteger()), long(member.value("mtimeNs").toInteger())}};
    ::futimens(fd, times);
}

}

namespace Restore {

Preview preview(const PackageReader::Package &package, const QStringList &items, const QString &home)
{
    Preview preview;
    const QString from = package.manifest.value("home").toString();
    const QHash<int, ItemInfo> chosen = chosenItems(package, items);
    QSet<QString> renamed;
    for (const QJsonValue &value : package.manifest.value("members").toArray()) {
        const QJsonObject member = value.toObject();
        const auto item = chosen.constFind(member.value("item").toInt());
        if (item == chosen.constEnd() || item->personal || from == home || member.value("piece").toInt() > 1)
            continue;
        const QString path = member.value("path").toString(), target = targetOf(member, *item, from, home);
        if (rewrites(member, *item, from, home))
            preview.rewritten << target;
        else if (member.value("homePath").toString() == QLatin1String("binary"))
            preview.notRewritten << target;
        if (target != path) {
            // The outermost renamed folder, once.
            const QStringList old = path.split('/'), now = target.split('/');
            int i = 0;
            while (old[i] == now[i])
                ++i;
            const QString folder = old.mid(0, i + 1).join('/');
            if (!renamed.contains(folder)) {
                renamed.insert(folder);
                preview.renamed << qMakePair(folder, now.mid(0, i + 1).join('/'));
            }
        }
    }
    return preview;
}

QString keptReason()
{
    return tr("Something was already there, so it was kept.");
}

QHash<QString, Changes> changes(const PackageReader::Package &package, const Options &options)
{
    QHash<QString, Changes> all;
    const QString from = package.manifest.value("home").toString();
    const QHash<int, ItemInfo> chosen = chosenItems(package, options.items);
    const QJsonArray items = package.manifest.value("items").toArray();
    for (const QJsonValue &value : package.manifest.value("members").toArray()) {
        const QJsonObject member = value.toObject();
        const int index = member.value("item").toInt();
        const auto item = chosen.constFind(index);
        if (item == chosen.constEnd() || member.value("piece").toInt() > 1)
            continue;
        const QString rel = targetOf(member, *item, from, options.home), target = options.home + '/' + rel;
        if (!PathSafety::isSafeRelative(rel))
            continue;
        const bool link = member.contains("target");
        const QString pointsTo = link ? linkFor(member, *item, from, options.home) : QString();
        if (link && !staysInHome(target, pointsTo, options.home))
            continue;  // left out
        Changes &these = all[items.at(index).toObject().value("id").toString()];
        // Only one of Omarchy's own files is read, to see whether it's the same already: any other stays.
        if (!exists(target))
            these.added << rel;
        else if (!isDefault(rel, options) || QFileInfo(target).isDir()
                 || (link && QFileInfo(target).isSymLink() && checksum(target) == linkChecksum(encoded(pointsTo)))
                 || (!link && !rewrites(member, *item, from, options.home) && !member.contains("pieces")
                     && checksum(target) == member.value("sha256").toString().toLatin1()))
            these.kept << rel;
        else
            these.replaced << rel;
    }
    return all;
}

Result restore(const PackageReader::Package &package, const Options &options)
{
    Result result;
    const QString home = QDir::cleanPath(options.home), from = package.manifest.value("home").toString();
    const bool encrypted = package.manifest.value("encrypted").toBool();
    const QHash<int, ItemInfo> chosen = chosenItems(package, options.items);

    // What to write, checked whole before anything is: a package naming a path
    // outside the home folder is refused, not partly restored (§8).
    QList<QJsonObject> wanted;
    qint64 total = 0;
    for (const QJsonValue &value : package.manifest.value("members").toArray()) {
        const QJsonObject member = value.toObject();
        const auto item = chosen.constFind(member.value("item").toInt());
        if (item == chosen.constEnd() || (item->secret && !encrypted))
            continue;
        const QString path = member.value("path").toString();
        const QString target = targetOf(member, *item, from, home);
        if (!options.under.isEmpty() && (!target.startsWith(options.under) || member.contains("target")))
            continue;
        if (!PathSafety::isSafeRelative(path) || !PathSafety::isSafeRelative(target)
            || !member.value("name").toString().startsWith(QStringLiteral("files/") + path)) {
            result.error = tr("The package names a file outside the home folder, so it can't be restored: %1").arg(path);
            return result;
        }
        wanted << member;
        total += member.value("size").toInteger();
    }
    // Files left per item, so each item can be called done as its last one is dealt with.
    const QJsonArray items = package.manifest.value("items").toArray();
    QHash<int, int> left;
    for (const QJsonObject &member : std::as_const(wanted))
        ++left[member.value("item").toInt()];
    const auto itemDone = [&](int index) {
        if (options.itemDone)
            options.itemDone(items.at(index).toObject().value("id").toString());
    };
    for (auto it = chosen.constBegin(); it != chosen.constEnd(); ++it)
        if (!left.contains(it.key()))
            itemDone(it.key());  // nothing of it to write

    if (!PackageWriter::hasRoomFor(home, total)) {
        result.error = tr("There isn't enough free space in the home folder.");
        return result;
    }

    // Carry on from the journal: written files stay, a write cut off is undone.
    Journal journal;
    journal.folder = options.journal;
    QStringList dirs;
    QSet<QString> written;
    for (const Entry &entry : readJournal(options.journal, &dirs)) {
        if (entry.done)
            written.insert(entry.path);
        else if (!entry.dropped)
            rollBack(home, options.journal, entry);
    }
    QDir().mkpath(options.journal);
    journal.file.setFileName(options.journal + QStringLiteral("/journal.jsonl"));
    if (!journal.file.open(QIODevice::Append)) {
        result.error = tr("Could not write to %1.").arg(options.journal);
        return result;
    }
    // Omamove's own folders, whichever step this is: a package writing its journals or its
    // source could make a later step, or Undo, act on files it never restored.
    const QStringList ownFolders{QDir::cleanPath(options.journal), home + QStringLiteral("/.local/state/omamove"),
                                 home + QStringLiteral("/.local/share/omamove")};

    // The file being written, which for a big one spans several members.
    struct Open {
        QString rel, target, temp;
        int fd = -1;
        bool backup = false;
        bool rewrite = false;
        QByteArray content;  // a file to rewrite, held whole
        QCryptographicHash whole{QCryptographicHash::Sha256};
        int nextPiece = 1;
    };
    std::unique_ptr<Open> open;
    const auto abandon = [&](const QString &reason) {
        if (open->fd >= 0)
            ::close(open->fd);
        removeFile(open->temp);
        rollBack(home, options.journal, Entry(open->rel, open->backup));
        journal.add({{"dropped", open->rel}});
        result.skipped << Skip{open->rel, reason};
        open.reset();
    };

    const QJsonValue folders = package.manifest.value("folders");
    QSet<QString> skippedPaths;
    qint64 done = 0;
    QString error;
    const auto visit = [&](const QJsonObject &member, const PackageReader::Read &read) -> bool {
        const ItemInfo item = chosen.value(member.value("item").toInt());
        const QString rel = targetOf(member, item, from, home);
        const QString target = home + '/' + rel;
        const int piece = member.value("piece").toInt(), pieces = member.value("pieces").toInt();
        const qint64 size = member.value("size").toInteger();
        const auto next = [&] {
            done += size;
            const int index = member.value("item").toInt();
            if (--left[index] == 0)
                itemDone(index);
            if (options.progress && !options.progress(done, total)) {
                result.status = Result::Cancelled;
                return false;
            }
            return true;
        };
        const auto skip = [&](const QString &reason) {
            if (!skippedPaths.contains(rel)) {
                skippedPaths.insert(rel);
                result.skipped << Skip{rel, reason};
            }
            return next();
        };

        if (piece > 1) {
            // The rest of a big file: on to the one open, unless it was skipped.
            if (!open || open->rel != rel)
                return next();
        } else {
            if (open)
                abandon(tr("Part of it is missing from the package."));
            if (written.contains(rel) || skippedPaths.contains(rel))
                return next();
            if (std::any_of(ownFolders.cbegin(), ownFolders.cend(), [&](const QString &own) { return PathSafety::isBeneath(target, own); }))
                return skip(tr("Omamove's own files are not restored."));

            // Folders on the way, journalled before they are made so Undo can remove them.
            QString folderError;
            const QString parent = QFileInfo(rel).path();
            if (parent != QLatin1String(".")) {
                QString cursor;
                QList<QPair<QString, int>> made;  // the new folders, with the permissions they had
                const QStringList parts = parent.split('/');
                for (qsizetype i = 0; i < parts.size(); ++i) {
                    cursor = cursor.isEmpty() ? parts[i] : cursor + '/' + parts[i];
                    if (exists(home + '/' + cursor))
                        continue;
                    journal.add({{"dir", cursor}});
                    // Recorded under its old name, which has as many parts. A package from before
                    // they were recorded gets private folders for its secrets.
                    const int mode = folders.isUndefined() ? (item.secret ? 0700 : 0)
                        : folders[member.value("path").toString().section('/', 0, i)].toInt();
                    if (mode != 0)
                        made << qMakePair(home + '/' + cursor, (mode & 0777) | 0700);
                }
                if (!PathSafety::createSafeParents(home, parent, &folderError))
                    return skip(tr("A folder on its way is a link or a file."));
                for (const auto &folder : std::as_const(made))
                    ::chmod(encoded(folder.first).constData(), mode_t(folder.second));
            }

            // What's already there: Omarchy's own defaults make way; anything else stays (§5.3).
            struct stat st {};
            const bool there = ::lstat(encoded(target).constData(), &st) == 0;
            if (there && S_ISDIR(st.st_mode))
                return skip(tr("A folder is in the way."));
            if (there && !rewrites(member, item, from, home) && pieces == 0
                && checksum(target) == member.value("sha256").toString().toLatin1())
                return next();  // already the same
            const bool replaceable = !rel.contains(QLatin1String("/.git/"))
                && std::any_of(options.replace.begin(), options.replace.end(), [&](const QString &folder) { return rel.startsWith(folder); });
            if (there && !replaceable && !isDefault(rel, options))
                return skip(keptReason());

            if (member.contains("target")) {
                // A link stays a link; one leading out of the home folder is left out.
                const QString pointsTo = linkFor(member, item, from, home);
                if (there && S_ISLNK(st.st_mode) && checksum(target) == linkChecksum(encoded(pointsTo)))
                    return next();  // already the same
                if (!staysInHome(target, pointsTo, home))
                    return skip(tr("It is a link that leads outside the home folder."));
                journal.add({{"intent", rel}, {"backup", there}});
                if (there && !moveTo(target, journal.backup(rel))) {
                    journal.add({{"dropped", rel}});
                    return skip(tr("Could not move the file that was there aside."));
                }
                const QString temp = tempFor(target);
                removeFile(temp);
                if (::symlink(encoded(pointsTo).constData(), encoded(temp).constData()) != 0
                    || ::rename(encoded(temp).constData(), encoded(target).constData()) != 0) {
                    removeFile(temp);
                    rollBack(home, options.journal, Entry(rel, there));
                    journal.add({{"dropped", rel}});
                    return skip(tr("Could not write it."));
                }
                journal.add({{"done", rel}, {"sha256", QString::fromLatin1(linkChecksum(encoded(pointsTo)))}});
                ++result.written;
                return next();
            }

            journal.add({{"intent", rel}, {"backup", there}});
            if (there && !moveTo(target, journal.backup(rel))) {
                journal.add({{"dropped", rel}});
                return skip(tr("Could not move the file that was there aside."));
            }
            open = std::make_unique<Open>();
            open->rel = rel;
            open->target = target;
            open->temp = tempFor(target);
            open->backup = there;
            open->rewrite = rewrites(member, item, from, home);
            removeFile(open->temp);
            open->fd = ::open(encoded(open->temp).constData(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            if (open->fd < 0) {
                rollBack(home, options.journal, Entry(rel, there));
                journal.add({{"dropped", rel}});
                open.reset();
                return skip(tr("Could not write it."));
            }
        }

        if (piece > 0 && piece != open->nextPiece) {
            abandon(tr("Part of it is missing from the package."));
            return next();
        }
        // The member's bytes, checked against the index as they arrive.
        QCryptographicHash hash(QCryptographicHash::Sha256);
        QByteArray buffer(1 << 20, Qt::Uninitialized);
        bool wrote = true;
        for (qint64 n; (n = read(buffer.data(), buffer.size())) != 0;) {
            if (n < 0) {
                abandon(tr("It is damaged in the package."));
                error = tr("A part of the package is damaged.");
                return false;
            }
            const QByteArrayView chunk(buffer.constData(), n);
            hash.addData(chunk);
            if (open->rewrite && open->content.size() + n > size) {
                abandon(tr("It is damaged in the package."));  // longer than the index says
                return next();
            } else if (open->rewrite)
                open->content += chunk;
            else {
                open->whole.addData(chunk);
                wrote = wrote && ::write(open->fd, chunk.data(), size_t(n)) == n;
            }
        }
        if (hash.result().toHex() != member.value("sha256").toString().toLatin1()) {
            abandon(tr("It is damaged in the package."));
            return next();
        }
        if (open->rewrite) {
            const QByteArray content = PathRewrite::rewrite(open->content, from, home);
            open->whole.addData(content);
            wrote = ::write(open->fd, content.constData(), size_t(content.size())) == content.size();
        }
        if (!wrote) {
            abandon(tr("Could not write it."));
            return next();
        }
        if (piece > 0 && piece < pieces) {
            ++open->nextPiece;
            return next();
        }

        // Whole: its permissions and time, then into place.
        ::fchmod(open->fd, mode_t(member.value("mode").toInt() & (options.under.isEmpty() ? 0777 : 0666)));  // never setuid, setgid or sticky
        setTimes(open->fd, member);
        ::close(open->fd);
        open->fd = -1;
        if (::rename(encoded(open->temp).constData(), encoded(open->target).constData()) != 0) {
            abandon(tr("Could not write it."));
            return next();
        }
        journal.add({{"done", rel}, {"sha256", QString::fromLatin1(open->whole.result().toHex())}});
        ++result.written;
        open.reset();
        return next();
    };

    const QSet<QString> names = [&] {
        QSet<QString> set;
        for (const QJsonObject &member : wanted)
            set.insert(member.value("name").toString());
        return set;
    }();
    const bool finished = PackageReader::forEachMember(
        package, [&](const QJsonObject &member) { return names.contains(member.value("name").toString()); }, visit,
        &error);
    if (open)
        abandon(result.status == Result::Cancelled ? tr("Stopped before it was written.")
                                                   : tr("Part of it is missing from the package."));
    ::syncfs(journal.file.handle());
    if (result.status == Result::Cancelled)
        return result;
    if (!finished) {
        result.error = error;
        return result;
    }
    result.status = Result::Done;
    return result;
}

UndoResult undo(const QString &journal, const QString &home)
{
    UndoResult result;
    QStringList dirs;
    const QList<Entry> entries = readJournal(journal, &dirs);
    QByteArray keep;
    for (auto it = entries.crbegin(); it != entries.crend(); ++it) {
        const Entry &entry = *it;
        const QString target = home + '/' + entry.path, backup = journal + QStringLiteral("/backup/") + entry.path;
        if (entry.dropped || linkOnTheWay(home, entry.path))
            continue;
        if (!entry.done) {
            rollBack(home, journal, entry);
            continue;
        }
        const bool there = exists(target);
        if (there && checksum(target) != entry.sha256) {
            // Changed since the restore: the user's now. Its backup stays where it is.
            result.kept << entry.path;
            keep += QJsonDocument(QJsonObject{{"intent", entry.path}, {"backup", entry.backup}}).toJson(QJsonDocument::Compact) + '\n';
            keep += QJsonDocument(QJsonObject{{"done", entry.path}, {"sha256", QString::fromLatin1(entry.sha256)}}).toJson(QJsonDocument::Compact) + '\n';
            continue;
        }
        if (there && removeFile(target) && !entry.backup)
            ++result.removed;
        if (entry.backup && exists(backup) && moveTo(backup, target))
            ++result.putBack;
    }
    for (auto it = dirs.crbegin(); it != dirs.crend(); ++it)
        QDir(home).rmdir(*it);  // only when empty

    if (result.kept.isEmpty()) {
        QDir(journal).removeRecursively();
    } else {
        QSaveFile file(journal + QStringLiteral("/journal.jsonl"));
        file.setDirectWriteFallback(false);
        if (file.open(QIODevice::WriteOnly) && file.write(keep) == keep.size())
            file.commit();
    }
    std::reverse(result.kept.begin(), result.kept.end());
    return result;
}

bool inSandbox(const QString &cmdline)
{
    QFile file(cmdline);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QList<QByteArray> words = file.readAll().simplified().split(' ');
    return std::any_of(words.begin(), words.end(), [](const QByteArray &word) { return word.startsWith("sbuser="); });
}

QStringList usedSigns(const QString &home, const QStringList &packagesBeyond, bool sandbox, const QStringList &ignore)
{
    QStringList signs;
    const auto ignored = [&](const QString &path) {
        return std::any_of(ignore.cbegin(), ignore.cend(), [&](const QString &prefix) { return !prefix.isEmpty() && path.startsWith(prefix); });
    };
    // Personal folders with something in them, counted so a lone screenshot reads as one.
    // Omarchy makes ~/Work and its tries/ itself.
    for (const QFileInfo &folder : QDir(home).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (sandbox && folder.fileName() == QLatin1String("Sandbox"))
            continue;
        QDirIterator files(folder.filePath(), QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
        int count = 0;
        constexpr int most = 1000;  // enough to say "a lot" without walking a whole disk
        while (files.hasNext() && count < most)
            count += !ignored(files.next());
        if (count >= most)
            signs << tr("Files in %1 (more than %L2)").arg(QStringLiteral("~/") + folder.fileName()).arg(most);
        else if (count > 0)
            signs << tr("Files in %1 (%Ln files)", nullptr, count).arg(QStringLiteral("~/") + folder.fileName());
    }
    const auto hasFiles = [&](const QString &rel) {
        return QDirIterator(home + '/' + rel, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories).hasNext();
    };
    if (hasFiles(QStringLiteral(".claude/projects")))
        signs << tr("Claude Code history");
    if (hasFiles(QStringLiteral(".codex/sessions")))
        signs << tr("Codex history");
    // shortcut: a browsing history over 1 MiB counts as a profile in use; an
    // opened-once profile stays under it. Look at bookmarks too if this misjudges.
    const QStringList histories{".config/chromium/Default/History", ".config/BraveSoftware/Brave-Browser/Default/History",
                                ".config/google-chrome/Default/History"};
    for (const QString &history : histories)
        if (QFileInfo(home + '/' + history).size() > (1 << 20))
            signs << tr("Browser data in %1").arg(QStringLiteral("~/") + history.section('/', 0, -3));
    for (const QString &profiles : {QStringLiteral(".mozilla/firefox"), QStringLiteral(".zen")})
        for (const QFileInfo &profile : QDir(home + '/' + profiles).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
            if (QFileInfo(profile.filePath() + QStringLiteral("/places.sqlite")).size() > (1 << 20))
                signs << tr("Browser data in %1").arg(QStringLiteral("~/") + profiles + '/' + profile.fileName());
    // Omamove and what it needs are expected on the new machine.
    QStringList extra = packagesBeyond;
    extra.removeIf([](const QString &name) { return name == QLatin1String("omamove") || name == QLatin1String("age"); });
    if (!extra.isEmpty() && !sandbox)
        signs << tr("%Ln packages installed beyond Omarchy's own", nullptr, int(extra.size()));
    return signs;
}

}
