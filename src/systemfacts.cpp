#include "systemfacts.h"

#include "pathsafety.h"

#include <algorithm>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QProcess>
#include <QUrl>
#include <QRegularExpression>
#include <QHash>
#include <QStandardPaths>

namespace SystemFacts {
namespace {

// Runs a read-only command; ok is false when it is missing or fails.
QString run(const QString &program, const QStringList &arguments, bool *ok = nullptr, bool withErrors = true)
{
    if (ok)
        *ok = false;
    if (QStandardPaths::findExecutable(program).isEmpty())
        return {};
    QProcess process;
    if (withErrors)
        process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(program, arguments);
    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished();
        return {};
    }
    if (ok)
        *ok = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    return QString::fromUtf8(process.readAll());
}

// The origin url from a clone's .git/config, read as text so nothing runs.
QString originUrl(const QString &folder)
{
    QFile config(folder + "/.git/config");
    if (!config.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    bool inOrigin = false;
    while (!config.atEnd()) {
        const QString line = QString::fromUtf8(config.readLine()).trimmed();
        if (line.startsWith('['))
            inOrigin = line == QLatin1String("[remote \"origin\"]");
        else if (inOrigin && line.startsWith(QLatin1String("url")) && line.contains('=')) {
            // A token in the address (https://user:token@host) would travel in the clear, in the
            // package's list; ssh keeps its user, which isn't a secret, and loses only a password.
            QUrl url(line.section('=', 1).trimmed());
            if (url.scheme() == QLatin1String("ssh"))
                url.setPassword({});
            else if (url.isValid() && !url.scheme().isEmpty())
                url.setUserInfo({});
            return url.isValid() && !url.scheme().isEmpty() ? url.toString() : line.section('=', 1).trimmed();
        }
    }
    return {};
}

// What the user changed in a clone: edits, files of their own, and commits that aren't in the
// repository it came from. Files the repository ignores and ones the user deleted aren't listed.
void findChanges(const QString &folder, Source *source)
{
    const auto git = [&](const QStringList &arguments, bool *ok) {
        // Nothing is written in the clone, and nothing its config names is run.
        return run(QStringLiteral("git"), QStringList{"--no-optional-locks", "-C", folder, "-c", "core.fsmonitor=false"} + arguments, ok, false);
    };
    bool ok = false;
    QString commit = git({"merge-base", "HEAD", "@{upstream}"}, &ok).trimmed();
    if (!ok)
        commit = git({"rev-parse", "HEAD"}, &ok).trimmed();
    static const QRegularExpression hash(QStringLiteral("\\A[0-9a-f]{40,64}\\z"));
    if (!ok || !hash.match(commit).hasMatch())
        return;
    QStringList files = git({"diff", "--name-only", "-z", "--no-ext-diff", "--no-textconv", "--no-renames", "--diff-filter=d", commit, "--"}, &ok)
                            .split(QChar(0), Qt::SkipEmptyParts);
    files += git({"ls-files", "--others", "--exclude-standard", "-z"}, &ok).split(QChar(0), Qt::SkipEmptyParts);
    files.removeIf([&](const QString &rel) { const QFileInfo info(folder + '/' + rel); return !info.isFile() && !info.isSymLink(); });
    files.removeDuplicates();
    files.sort();
    source->changed = files;
    if (!files.isEmpty())
        source->commit = commit;
}

}

QSet<QString> omarchyPackages(const QString &omarchyPath)
{
    QSet<QString> names;
    for (const QFileInfo &list : QDir(omarchyPath + "/install").entryInfoList({"*.packages"}, QDir::Files)) {
        QFile file(list.filePath());
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        while (!file.atEnd()) {
            const QString line = QString::fromUtf8(file.readLine()).section('#', 0, 0).trimmed();
            if (!line.isEmpty())
                names.insert(line);
        }
    }
    return names;
}

QStringList packagesBeyond(const QString &listing, const QSet<QString> &omarchy)
{
    QStringList out;
    for (const QString &line : listing.split('\n')) {
        const QString name = line.trimmed();
        if (!name.isEmpty() && !omarchy.contains(name))
            out << name;
    }
    return out;
}

QList<Source> sources(const QString &home, const QString &folder)
{
    QList<Source> out;
    const QString homePath = QDir(home).canonicalPath();
    for (const QFileInfo &info : QDir(home + '/' + folder).entryInfoList(QDir::Dirs | QDir::System | QDir::NoDotAndDotDot, QDir::Name)) {
        Source source;
        source.name = info.fileName();
        if (info.isSymLink()) {
            source.target = info.symLinkTarget();
            const bool inHome = source.target == homePath || source.target.startsWith(homePath + '/');
            source.kind = inHome ? QStringLiteral("link") : QStringLiteral("package");
        } else {
            source.url = originUrl(info.filePath());
            source.kind = source.url.isEmpty() ? QStringLiteral("hand-made") : QStringLiteral("git");
            if (source.kind == QLatin1String("git"))
                findChanges(info.filePath(), &source);
        }
        out << source;
    }
    return out;
}

namespace {

// A .desktop file's [Desktop Entry] keys, read by hand: QSettings would split an Exec line at its commas.
QHash<QString, QString> desktopKeys(const QString &path)
{
    QHash<QString, QString> keys;
    QFile desktop(path);
    if (!desktop.open(QIODevice::ReadOnly | QIODevice::Text))
        return keys;
    bool inEntry = false;
    while (!desktop.atEnd()) {
        const QString line = QString::fromUtf8(desktop.readLine()).trimmed();
        if (line.startsWith('['))
            inEntry = line == QLatin1String("[Desktop Entry]");
        else if (inEntry && line.contains('=') && !keys.contains(line.section('=', 0, 0).trimmed()))
            keys.insert(line.section('=', 0, 0).trimmed(), line.section('=', 1).trimmed());
    }
    return keys;
}

}

QHash<QString, QString> launcherNames(const QStringList &packages, QSet<QString> *system)
{
    QHash<QString, QString> names;
    // Held back by name too: a firmware or kernel bundle can hold no files of its own.
    static const QRegularExpression systemName(QStringLiteral("^(linux|nvidia)($|-)|-(firmware|ucode|dkms|driver)$|^(lib32-)?vulkan-"));
    // A library is a .so right in /usr/lib; one in a folder of its own there is a plugin (PHP, Hyprland), which is offered.
    static const QRegularExpression library(QStringLiteral("^/usr/lib/[^/]+\\.(so(\\.[0-9.]+)?|a)$|^/usr/lib/python3[^/]*/site-packages/"));
    static const QStringList systemFolders{"/boot/", "/usr/lib/modules/", "/usr/lib/firmware/", "/usr/src/", "/usr/share/fonts/",
                                           "/usr/share/fontconfig/", "/etc/fonts/", "/usr/include/", "/usr/lib/pkgconfig/", "/usr/lib32/",
                                           "/usr/share/vulkan/", "/usr/lib/dri/", "/usr/share/glvnd/", "/usr/share/egl/", "/usr/lib/udev/",
                                           "/usr/lib/cmake/", "/usr/share/gir-1.0/", "/usr/lib/girepository-1.0/"};
    // Licences and manuals say nothing either way, so a bundle holding only those (qemu-desktop) is offered.
    static const QStringList neutralFolders{"/usr/share/licenses/", "/usr/share/doc/", "/usr/share/man/", "/usr/share/info/",
                                            "/usr/share/locale/"};
    QSet<QString> offered, systemFiles, otherFiles;
    if (packages.isEmpty())
        return names;
    // One pacman call for all of them: each line is "package path".
    const QString listing = run(QStringLiteral("pacman"), QStringList{QStringLiteral("-Ql")} + packages);
    for (const QString &line : listing.split('\n', Qt::SkipEmptyParts)) {
        const QString package = line.section(' ', 0, 0), path = line.section(' ', 1);
        if (path.startsWith(QLatin1String("/usr/bin/")) && !path.endsWith('/'))
            offered.insert(package);
        if (!path.endsWith('/') && !std::any_of(neutralFolders.cbegin(), neutralFolders.cend(), [&](const QString &f) { return path.startsWith(f); })) {
            const bool sys = library.match(path).hasMatch()
                             || std::any_of(systemFolders.cbegin(), systemFolders.cend(), [&](const QString &f) { return path.startsWith(f); });
            (sys ? systemFiles : otherFiles).insert(package);
        }
        // Of several launchers, the one named after the package is the app itself (foot, not foot-server).
        const bool own = QFileInfo(path).completeBaseName() == package;
        if ((names.contains(package) && !own) || !path.startsWith(QLatin1String("/usr/share/applications/"))
            || !path.endsWith(QLatin1String(".desktop")))
            continue;
        const QHash<QString, QString> keys = desktopKeys(path);
        // A hidden entry (a helper, a URL handler) isn't the app itself.
        if (keys.value("Type") == QLatin1String("Application") && keys.value("NoDisplay") != QLatin1String("true")
            && !keys.value("Name").isEmpty())
            names.insert(package, keys.value("Name"));
    }
    if (system)
        for (const QString &package : packages)
            if (!names.contains(package) && !offered.contains(package)
                && (systemName.match(package).hasMatch() || (systemFiles.contains(package) && !otherFiles.contains(package))))
                system->insert(package);
    return names;
}

QList<WebApp> webApps(const QString &home)
{
    QList<WebApp> out;
    const QString launcher = QStringLiteral("omarchy-launch-webapp");
    for (const QFileInfo &file : QDir(home + "/.local/share/applications").entryInfoList({"*.desktop"}, QDir::Files, QDir::Name)) {
        const QHash<QString, QString> keys = desktopKeys(file.filePath());
        // Launchers may quote their arguments, as Omarchy's own Microsoft web apps do.
        const QStringList exec = QProcess::splitCommand(keys.value("Exec"));
        if (exec.size() < 2 || exec.first() != launcher)
            continue;
        WebApp app{keys.value("Name"), exec.at(1), keys.value("Icon"), {}};
        const QString iconFile = QStringLiteral(".local/share/icons/hicolor/256x256/apps/") + app.icon + ".png";
        if (QFileInfo(app.icon).isAbsolute())
            app.iconFile = PathSafety::relativeBelowHome(app.icon, home);  // empty for one outside the home folder
        else if (QFileInfo::exists(home + '/' + iconFile))
            app.iconFile = iconFile;
        out << app;
    }
    return out;
}

QHash<QString, PackageInfo> packageInfo(const QString &listing)
{
    QHash<QString, PackageInfo> found;
    QString name;
    for (const QString &line : listing.split('\n')) {
        const QString key = line.section(':', 0, 0).trimmed(), value = line.section(':', 1).trimmed();
        if (key == QLatin1String("Name"))
            name = value;
        if (name.isEmpty() || value == QLatin1String("None"))
            continue;
        if (key == QLatin1String("Version"))
            found[name].version = value;
        else if (key == QLatin1String("Description"))
            found[name].description = value;
        else if (key == QLatin1String("URL"))
            found[name].url = value;
    }
    return found;
}

Lists collect(const QString &home)
{
    Lists lists;
    // Every package, Omarchy's defaults too: the new computer decides what it already has, so
    // one a later Omarchy stops installing still comes back.
    lists.repo = packagesBeyond(run("pacman", {"-Qqen"}), {});
    lists.aur = packagesBeyond(run("pacman", {"-Qqem"}), {});
    lists.flatpak = packagesBeyond(run("flatpak", {"list", "--app", "--columns=application"}), {});
    lists.names = launcherNames(lists.repo + lists.aur, &lists.system);
    lists.packages = packageInfo(run("pacman", QStringList{"-Qi"} + lists.repo + lists.aur));
    for (const QString &line : run("flatpak", {"list", "--app", "--columns=application,name"}).split('\n', Qt::SkipEmptyParts))
        if (line.contains('\t'))
            lists.names.insert(line.section('\t', 0, 0).trimmed(), line.section('\t', 1).trimmed());
    lists.webApps = webApps(home);
    lists.plugins = sources(home, ".config/omarchy/plugins");
    lists.themes = sources(home, ".config/omarchy/themes");
    return lists;
}

QString notedReport(const QJsonArray &notes)
{
    QString report;
    for (const QJsonValue &value : notes) {
        const QJsonObject note = value.toObject();
        QStringList command;
        for (const QJsonValue &part : note.value("command").toArray())
            command << part.toString().replace(QLatin1String("{user}"), qEnvironmentVariable("USER"));
        if (command.isEmpty())
            continue;
        const QString program = command.takeFirst();
        bool ok = false;
        QString output = run(program, command, &ok).trimmed();
        if (QStandardPaths::findExecutable(program).isEmpty())
            output = QStringLiteral("(%1 is not installed)").arg(program);
        else if (!ok && output.isEmpty())
            output = QStringLiteral("(could not be read)");
        report += QStringLiteral("## %1\n$ %2\n%3\n\n")
                      .arg(note.value("label").toString(), (QStringList{program} + command).join(' '), output);
    }
    return report;
}

}
