#include "scanner.h"

#include "pathsafety.h"
#include "tokens.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

#include <algorithm>
#include <filesystem>
#include <functional>

namespace fs = std::filesystem;

namespace Scanner {
namespace {

QString decode(const fs::path &path) { return QFile::decodeName(QByteArray::fromStdString(path.string())); }
fs::path encode(const QString &path) { return fs::path(QFile::encodeName(path).toStdString()); }

QStringList strings(const QJsonValue &value)
{
    QStringList out;
    for (const QJsonValue &item : value.toArray())
        out << item.toString();
    return out;
}

QList<QRegularExpression> regexes(const QStringList &globs)
{
    QList<QRegularExpression> out;
    for (const QString &glob : globs)
        out << globRegex(glob);
    return out;
}

bool matchesAny(const QList<QRegularExpression> &patterns, const QString &rel)
{
    return std::any_of(patterns.begin(), patterns.end(),
                       [&](const QRegularExpression &re) { return re.match(rel).hasMatch(); });
}

// The part of a pattern before its first wildcard: the folder to walk.
QString fixedStart(const QString &glob)
{
    QStringList fixed;
    for (const QString &part : glob.split('/')) {
        if (part.contains('*'))
            break;
        fixed << part;
    }
    return fixed.join('/');
}

// Calls visit for every regular file and symlink at or below rel. Symlinks
// are reported, never followed; sockets and other special files are left out,
// and skip prunes a path with everything below it.
void walk(const QString &home, const QString &rel, const std::function<bool(const QString &)> &skip,
          const std::function<void(const QString &, qint64)> &visit)
{
    std::error_code error;
    const fs::path root = encode(home + '/' + rel);
    const fs::file_status status = fs::symlink_status(root, error);
    if (error || skip(rel))
        return;
    if (fs::is_symlink(status))
        return visit(rel, 0);
    if (fs::is_regular_file(status))
        return visit(rel, qint64(fs::file_size(root, error)));
    if (!fs::is_directory(status))
        return;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, error);
    for (; !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        std::error_code entryError;
        const QString path = rel + '/' + decode(it->path().lexically_relative(root));
        const fs::file_status entry = it->symlink_status(entryError);
        if (entryError)
            continue;
        if (skip(path)) {
            it.disable_recursion_pending();
            continue;
        }
        if (fs::is_symlink(entry))
            visit(path, 0);
        else if (fs::is_regular_file(entry))
            visit(path, qint64(it->file_size(entryError)));
    }
}

// Omarchy ships defaults only for .config; anything else, and a file Omarchy
// has no copy of, is the user's own.
// Lines in one file and not the other, each way: about what diff reports, without its alignment.
int differingLines(const QString &mine, const QString &shipped)
{
    QFile a(mine), b(shipped);
    if (!a.open(QIODevice::ReadOnly) || !b.open(QIODevice::ReadOnly))
        return 0;
    QHash<QByteArray, int> counts;
    for (const QByteArray &line : a.readAll().split('\n'))
        ++counts[line];
    for (const QByteArray &line : b.readAll().split('\n'))
        --counts[line];
    int differ = 0;
    for (const int count : std::as_const(counts))
        differ += std::abs(count);
    return differ;
}

bool differsFromDefault(const QString &home, const QString &omarchyConfig, const QString &rel)
{
    const QString prefix = QStringLiteral(".config/");
    if (!rel.startsWith(prefix) || QFileInfo(home + '/' + rel).isSymLink())
        return true;
    QFile mine(home + '/' + rel), shipped(omarchyConfig + '/' + rel.mid(prefix.size()));
    if (!mine.open(QIODevice::ReadOnly) || !shipped.open(QIODevice::ReadOnly) || mine.size() != shipped.size())
        return true;
    return mine.readAll() != shipped.readAll();
}

}

void forEachFile(const QString &home, const Item &item, const std::function<void(const QString &)> &visit)
{
    if (item.tree.isEmpty()) {
        for (const QString &rel : item.paths)
            visit(rel);
        return;
    }
    const QSet<QString> excluded(item.excluded.begin(), item.excluded.end());
    walk(home, item.tree, [&](const QString &rel) { return excluded.contains(rel); },
         [&](const QString &rel, qint64) { visit(rel); });
}

void findTokens(const QString &home, Item *item, const QSet<QString> &downloaded)
{
    item->tokens.clear();
    forEachFile(home, *item, [&](const QString &rel) {
        const QStringList parts = rel.split('/');
        if (std::any_of(parts.begin(), parts.end(), [&](const QString &part) { return downloaded.contains(part); }))
            return;
        const QString path = home + '/' + rel;
        if (const Tokens::Found found = Tokens::findIn(path); found.line > 0)
            item->tokens << Token{rel, found.line, found.kind, QFileInfo(path).size()};
    });
}

QJsonObject loadCatalogue(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

QRegularExpression globRegex(const QString &glob)
{
    QString re;
    for (int i = 0; i < glob.size(); ++i) {
        if (glob.mid(i, 3) == QLatin1String("**/")) {
            re += QStringLiteral("(?:.*/)?");
            i += 2;
        } else if (glob[i] == '*') {
            re += QStringLiteral("[^/]*");
        } else {
            re += QRegularExpression::escape(QString(glob[i]));
        }
    }
    return QRegularExpression(QStringLiteral("\\A") + re + QStringLiteral("(?:/.*)?\\z"));
}

QList<Item> scan(const QJsonObject &catalogue, const QString &home, const QString &omarchyConfig)
{
    const QList<QRegularExpression> globalExclude = regexes(strings(catalogue.value("exclude")));
    QSet<QString> claimed;
    QStringList wholes;  // paths the catalogue takes whole, with everything below
    QList<Item> items;

    // The folders Omarchy ships settings for that no entry, and nothing the catalogue
    // knows, names: an entry with omarchyFolders takes them, so a folder Omarchy adds
    // later is offered without a new entry.
    QStringList named = strings(catalogue.value("known"));
    for (const QJsonValue &value : catalogue.value("entries").toArray())
        for (const QString &glob : strings(value.toObject().value("include")))
            named << fixedStart(glob);
    QStringList unnamed;
    for (const QString &name : QDir(omarchyConfig).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name)) {
        const QString rel = QStringLiteral(".config/") + name;
        if (std::none_of(named.begin(), named.end(), [&](const QString &n) {
                return n == rel || n.startsWith(rel + '/') || rel.startsWith(n + '/');
            }))
            unnamed << rel;
    }

    // Catalogue entries, in order: a file goes to the first entry that wants
    // it, which is why secrets come first in the catalogue.
    for (const QJsonValue &value : catalogue.value("entries").toArray()) {
        const QJsonObject entry = value.toObject();
        Item item;
        item.id = entry.value("id").toString();
        item.group = entry.value("group").toString();
        item.app = entry.value("app").toString();
        item.label = entry.value("label").toString();
        item.hint = entry.value("hint").toString();
        item.travel = entry.value("travel").toString();
        item.hardware = entry.value("hardware").toBool();
        item.rewrite = entry.value("rewrite").toBool();

        const QStringList includes = entry.value("omarchyFolders").toBool() ? unnamed : strings(entry.value("include"));
        // A link out of the home folder is one a restore won't make, such as a service
        // turned on that comes with a package.
        const bool linksInHome = entry.value("linksInHome").toBool();
        const QList<QRegularExpression> wanted = regexes(includes);
        const QList<QRegularExpression> unwanted = regexes(strings(entry.value("exclude")));
        QStringList roots;
        for (const QString &glob : includes) {
            roots << fixedStart(glob);
            if (!glob.contains('*'))
                wholes << glob;
        }
        roots.sort();
        roots.removeDuplicates();

        const auto skip = [&](const QString &rel) { return matchesAny(globalExclude, rel) || matchesAny(unwanted, rel); };
        const auto take = [&](const QString &rel, qint64 size) {
            if (claimed.contains(rel) || !matchesAny(wanted, rel))
                return;
            if (linksInHome) {
                const QFileInfo info(home + '/' + rel);
                if (info.isSymLink() && !PathSafety::isBeneath(info.symLinkTarget(), home))
                    return;
            }
            claimed.insert(rel);
            item.paths << rel;
            item.size += size;
        };
        QString walked;
        for (const QString &root : roots) {
            if (root.isEmpty() || (!walked.isEmpty() && root.startsWith(walked + '/')))
                continue;
            walked = root;
            walk(home, root, skip, take);
        }
        // The disk lists a folder in any order; rows and files come in the same order everywhere.
        item.paths.sort();
        // A file the same as Omarchy's ships with every install, so it isn't offered.
        if (entry.value("defaults").toBool() && !entry.value("perFile").toBool())
            item.paths.removeIf([&](const QString &rel) {
                if (differsFromDefault(home, omarchyConfig, rel))
                    return false;
                item.size -= QFileInfo(home + '/' + rel).size();
                return true;
            });
        if (item.paths.isEmpty())
            continue;
        item.files = item.paths.size();
        item.large = item.size >= LargeSize;
        if (!entry.value("perFile").toBool()) {
            items << item;
            continue;
        }
        // Omarchy's own settings: a row for each file the user changed or added, and nothing for the
        // rest, which the new install has already. Samples never run, and .bak files are leftovers.
        const QJsonObject names = catalogue.value("fileNames").toObject();
        for (const QString &rel : std::as_const(item.paths)) {
            const QString name = QFileInfo(rel).fileName();
            if (name.endsWith(QLatin1String(".sample")) || name.contains(QLatin1String(".bak")))
                continue;
            const QString shipped = omarchyConfig + '/' + rel.mid(QStringLiteral(".config/").size());
            const bool own = !rel.startsWith(QLatin1String(".config/")) || !QFileInfo::exists(shipped);
            if (!own && !differsFromDefault(home, omarchyConfig, rel))
                continue;
            Item one = item;
            one.id = item.id + ':' + rel;
            one.label = rel.startsWith(QLatin1String(".config/")) ? rel.mid(QStringLiteral(".config/").size()) : rel;
            one.app = names.value(rel).toString();  // a file of the user's own keeps just its path
            one.paths = {rel};
            one.files = 1;
            one.size = QFileInfo(home + '/' + rel).size();
            one.large = one.size >= LargeSize;
            one.differs = own ? 0 : std::max(1, differingLines(home + '/' + rel, shipped));
            items << one;
        }
    }

    // A Hyprland file that loads one of the user's own files ("require('hypr.extras')") stops
    // Hyprland's config without it: the new install has no copy of its own, so they tick together.
    QHash<QString, QString> ownFiles;  // path -> item id
    for (const Item &item : std::as_const(items))
        if (item.differs == 0)
            ownFiles.insert(item.paths.value(0), item.id);
    static const QRegularExpression required(QStringLiteral("require\\s*\\(?\\s*[\"']hypr\\.([\\w./-]+)[\"']"));
    for (Item &item : items) {
        const QString rel = item.paths.value(0);
        if (item.differs < 0 || !rel.startsWith(QLatin1String(".config/hypr/")) || !rel.endsWith(QLatin1String(".lua")))
            continue;
        QFile file(home + '/' + rel);
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString text = QString::fromUtf8(file.read(1 << 20));
        for (auto it = required.globalMatch(text); it.hasNext();) {
            const QString needed = QStringLiteral(".config/hypr/") + it.next().captured(1).replace('.', '/') + QStringLiteral(".lua");
            if (const QString id = ownFiles.value(needed); !id.isEmpty() && id != item.id && !item.needs.contains(id))
                item.needs << id;
        }
    }

    const auto addTree = [&](Item item, const std::function<bool(const QString &)> &skip) {
        item.travel = QStringLiteral("copy");
        // What the walk leaves out is kept, so the writer can replay it exactly.
        const auto skipAndNote = [&](const QString &rel) {
            if (!skip(rel))
                return false;
            item.excluded << rel;
            return true;
        };
        walk(home, item.tree, skipAndNote, [&](const QString &rel, qint64 size) {
            if (claimed.contains(rel)) {
                item.excluded << rel;  // a catalogue item has it: a secret in an unknown app's folder stays a secret
                return;
            }
            item.size += size;
            ++item.files;
        });
        item.large = item.size >= LargeSize;
        if (item.files > 0)
            items << item;
    };

    // Personal files: every visible folder in home, whole; loose files and
    // links at the top go together.
    Item loose;
    loose.id = QStringLiteral("personal:home");
    loose.group = QStringLiteral("personal");
    loose.label = QT_TR_NOOP("Files in your home folder");  // English here; translated where it is shown
    loose.travel = QStringLiteral("copy");
    const QDir homeDir(home);
    for (const QFileInfo &info : homeDir.entryInfoList(QDir::AllEntries | QDir::System | QDir::NoDotAndDotDot, QDir::Name)) {
        if (info.isDir() && !info.isSymLink()) {
            Item item;
            item.id = QStringLiteral("personal:") + info.fileName();
            item.group = QStringLiteral("personal");
            item.label = info.fileName();
            item.tree = info.fileName();
            addTree(item, [](const QString &) { return false; });
        } else {
            loose.paths << info.fileName();
            loose.size += info.isSymLink() ? 0 : info.size();
        }
    }
    loose.files = loose.paths.size();
    loose.large = loose.size >= LargeSize;
    if (loose.files > 0)
        items << loose;

    // Other: whatever the catalogue doesn't know, under the roots it names,
    // without caches and rebuildable folders.
    const QStringList known = strings(catalogue.value("known"));
    const QStringList excludedPaths = strings(catalogue.value("otherExclude"));
    const QStringList excludedNameList = strings(catalogue.value("otherExcludeNames"));
    const QSet<QString> excludedNames(excludedNameList.begin(), excludedNameList.end());
    // A folder the catalogue knows as a whole is left out; one it only takes
    // some files from is offered with the rest.
    const auto covered = [&](const QString &rel) {
        const auto inside = [&](const QString &k) { return !k.isEmpty() && (k == rel || rel.startsWith(k + '/')); };
        return std::any_of(wholes.begin(), wholes.end(), inside)
            || std::any_of(known.begin(), known.end(), [&](const QString &k) { return inside(k) || k.startsWith(rel + '/'); });
    };
    const auto junk = [&](const QString &rel) {
        if (matchesAny(globalExclude, rel))
            return true;
        const QStringList parts = rel.split('/');
        return std::any_of(parts.begin(), parts.end(), [&](const QString &part) { return excludedNames.contains(part); });
    };
    for (const QString &root : strings(catalogue.value("otherRoots"))) {
        const bool top = root == QLatin1String(".");
        const QDir dir(home + '/' + root);
        for (const QString &name : dir.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name)) {
            if (top && !name.startsWith('.'))
                continue;  // visible ones are personal files
            const QString rel = top ? name : root + '/' + name;
            if (excludedPaths.contains(rel) || covered(rel))
                continue;
            Item item;
            item.id = QStringLiteral("other:") + rel;
            item.group = QStringLiteral("other");
            item.label = rel;
            item.tree = rel;
            addTree(item, junk);
        }
    }

    // A settings file can hold a token too (.bashrc, a tool's config), so each is read for one.
    // Personal files aren't; nor are conversations and browser profiles, which the catalogue marks.
    QSet<QString> unread;
    for (const QJsonValue &value : catalogue.value("entries").toArray())
        if (!value.toObject().value("tokens").toBool(true))
            unread.insert(value.toObject().value("id").toString());
    const QStringList folders = strings(catalogue.value("downloadedNames"));
    const QSet<QString> downloaded(folders.begin(), folders.end());
    for (Item &item : items)
        if (item.travel == QLatin1String("copy") && item.group != QLatin1String("personal") && !unread.contains(item.id))
            findTokens(home, &item, downloaded);
    return items;
}

}
