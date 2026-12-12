#include "systemfacts.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QProcess>
#include <QHash>
#include <QStandardPaths>

namespace SystemFacts {
namespace {

// Runs a read-only command; ok is false when it is missing or fails.
QString run(const QString &program, const QStringList &arguments, bool *ok = nullptr)
{
    if (ok)
        *ok = false;
    if (QStandardPaths::findExecutable(program).isEmpty())
        return {};
    QProcess process;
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
        else if (inOrigin && line.startsWith(QLatin1String("url")) && line.contains('='))
            return line.section('=', 1).trimmed();
    }
    return {};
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
        }
        out << source;
    }
    return out;
}

QList<WebApp> webApps(const QString &home)
{
    QList<WebApp> out;
    const QString launcher = QStringLiteral("omarchy-launch-webapp");
    for (const QFileInfo &file : QDir(home + "/.local/share/applications").entryInfoList({"*.desktop"}, QDir::Files, QDir::Name)) {
        // Read by hand: QSettings would split an Exec line at its commas.
        QFile desktop(file.filePath());
        if (!desktop.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        QHash<QString, QString> keys;
        bool inEntry = false;
        while (!desktop.atEnd()) {
            const QString line = QString::fromUtf8(desktop.readLine()).trimmed();
            if (line.startsWith('['))
                inEntry = line == QLatin1String("[Desktop Entry]");
            else if (inEntry && line.contains('=') && !keys.contains(line.section('=', 0, 0)))
                keys.insert(line.section('=', 0, 0).trimmed(), line.section('=', 1).trimmed());
        }
        // Launchers may quote their arguments, as Omarchy's own Microsoft web apps do.
        const QStringList exec = QProcess::splitCommand(keys.value("Exec"));
        if (exec.size() < 2 || exec.first() != launcher)
            continue;
        WebApp app{keys.value("Name"), exec.at(1), keys.value("Icon"), {}};
        const QString iconFile = QStringLiteral(".local/share/icons/hicolor/256x256/apps/") + app.icon + ".png";
        if (QFileInfo(app.icon).isAbsolute())
            app.iconFile = QDir(home).relativeFilePath(app.icon);
        else if (QFileInfo::exists(home + '/' + iconFile))
            app.iconFile = iconFile;
        out << app;
    }
    return out;
}

Lists collect(const QString &home, const QString &omarchyPath)
{
    Lists lists;
    const QSet<QString> omarchy = omarchyPackages(omarchyPath);
    lists.repo = packagesBeyond(run("pacman", {"-Qqen"}), omarchy);
    lists.aur = packagesBeyond(run("pacman", {"-Qqem"}), omarchy);
    lists.flatpak = packagesBeyond(run("flatpak", {"list", "--app", "--columns=application"}), {});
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
