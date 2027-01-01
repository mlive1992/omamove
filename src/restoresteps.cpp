#include "restoresteps.h"

#include "diagnosticlog.h"
#include "pathsafety.h"
#include "secret.h"
#include "systemfacts.h"

#include <QDir>
#include <QElapsedTimer>
#include <QEventLoopLocker>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QCoreApplication>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QThread>
#include <QUrl>

#include <algorithm>
#include <csignal>
#include <optional>
#include <tuple>
#include <unistd.h>

namespace {

// Runs a command to its end, on the worker thread, returning its output.
QByteArray output(const QString &program, const QStringList &arguments, int *code = nullptr)
{
    QProcess process;
    process.start(program, arguments);
    process.waitForFinished(-1);
    if (code)
        *code = process.exitStatus() == QProcess::NormalExit && process.error() == QProcess::UnknownError ? process.exitCode() : -1;
    return process.readAllStandardOutput();
}

}  // namespace

// Each error `Hyprland --verify-config` reports, by its first line: what comes before its
// "Config parsing result:" line is Hyprland's own log, and a Lua error's search paths and
// stack trace follow it indented, part of the same error, not more of them.
QSet<QString> hyprlandErrors(const QByteArray &text)
{
    QSet<QString> set;
    const QString all = QString::fromUtf8(text);
    const qsizetype result = all.indexOf(QLatin1String("Config parsing result:"));
    if (result < 0)
        return set;
    for (const QString &line : all.mid(result).split('\n', Qt::SkipEmptyParts).mid(1)) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || line.front().isSpace() || trimmed == QLatin1String("stack traceback:")
            || trimmed == QLatin1String("config ok"))
            continue;
        set.insert(trimmed);
    }
    return set;
}

namespace {

QSet<QString> lines(const QByteArray &text)
{
    QSet<QString> set;
    for (const QString &line : QString::fromUtf8(text).split('\n', Qt::SkipEmptyParts))
        set.insert(line.trimmed());
    set.remove(QString());
    return set;
}

// One word for the shell, whatever it holds.
QString quoted(const QString &text)
{
    return '\'' + QString(text).replace('\'', QLatin1String("'\\''")) + '\'';
}

QJsonObject outcomeJson(const RestoreSteps::Outcome &o)
{
    QJsonArray skipped;
    for (const Restore::Skip &skip : o.skipped)
        skipped.append(QJsonArray{skip.path, skip.reason});
    QJsonArray replacements;
    for (const RestoreSteps::Replacement &r : o.replacements)
        replacements.append(QJsonObject{{"instead", r.instead}, {"name", r.name}, {"version", r.version}, {"had", r.had}, {"outOfDate", r.outOfDate}});
    return {{"finished", o.finished}, {"ok", o.ok}, {"error", o.error}, {"notes", QJsonArray::fromStringList(o.notes)},
            {"failed", QJsonArray::fromStringList(o.failed)}, {"missingIds", QJsonArray::fromStringList(o.missingIds)}, {"inUse", o.inUse},
            {"skipped", skipped}, {"written", o.written}, {"replacements", replacements}};
}

RestoreSteps::Outcome outcomeFrom(const QJsonObject &json)
{
    RestoreSteps::Outcome o;
    o.finished = json.value("finished").toBool();
    o.ok = json.value("ok").toBool();
    o.error = json.value("error").toString();
    for (const QJsonValue &note : json.value("notes").toArray())
        o.notes << note.toString();
    for (const QJsonValue &failed : json.value("failed").toArray())
        o.failed << failed.toString();
    o.inUse = json.value("inUse").toBool();
    for (const QJsonValue &id : json.value("missingIds").toArray())
        o.missingIds << id.toString();
    for (const QJsonValue &skip : json.value("skipped").toArray())
        o.skipped << Restore::Skip{skip.toArray().at(0).toString(), skip.toArray().at(1).toString()};
    o.written = json.value("written").toInt();
    for (const QJsonValue &value : json.value("replacements").toArray()) {
        const QJsonObject r = value.toObject();
        o.replacements << RestoreSteps::Replacement{r.value("instead").toString(), r.value("name").toString(), r.value("version").toString(),
                                                    r.value("had").toString(), r.value("outOfDate").toBool()};
    }
    return o;
}

// The file-restoring steps, newest first, as Undo takes them back.
const QStringList journals{"secrets", "personal", "settings", "plugins-themes", "apps"};

}

RestoreSteps::RestoreSteps(const Config &config, QObject *parent) : QObject(parent), m_config(config)
{
    // A step's commands run detached, so they outlive the app; the script says
    // it's done by leaving a status file, and the state folder's change says so
    // here: no polling. The folder is made only once a restore starts.
    m_watcher = new QFileSystemWatcher(this);
    connect(m_watcher, &QFileSystemWatcher::fileChanged, this, &RestoreSteps::logChanged);
    if (m_config.helper.isEmpty())
        m_config.helper = QCoreApplication::applicationFilePath();
}

RestoreSteps::~RestoreSteps()
{
    for (QThread *thread : std::as_const(m_threads))
        thread->wait();
    wipe(m_package.identity);
    wipe(m_identity);
}

void RestoreSteps::watchState()
{
    if (!m_watcher->directories().contains(m_config.state))
        m_watcher->addPath(m_config.state);
    if (QFileInfo::exists(logFile()) && !m_watcher->files().contains(logFile()))
        m_watcher->addPath(logFile());
}

QString RestoreSteps::logFile() const
{
    return m_config.state + QStringLiteral("/step.log");
}

QString RestoreSteps::log() const
{
    QFile file(logFile());
    if (!file.open(QIODevice::ReadOnly))
        return {};
    file.seek(qMax<qint64>(0, file.size() - 64 * 1024));
    QString text = QString::fromUtf8(file.readAll());
    // Colours and cursor moves are dropped; a line redrawn with \r keeps its last drawing.
    static const QRegularExpression escapes(QStringLiteral("\x1b\\[[0-9;?]*[A-Za-z]|\x1b\\][^\x07\x1b]*(\x07|\x1b\\\\)|\x1b[()][A-Z0-9]"));
    text.remove(escapes);
    QStringList lines = text.split('\n');
    for (QString &line : lines)
        line = line.mid(line.lastIndexOf('\r', line.endsWith('\r') ? line.size() - 2 : -1) + 1).remove('\r');
    return lines.join('\n').trimmed();
}

bool RestoreSteps::needsPassword() const
{
    const Outcome current = m_outcomes.value(m_step);
    if (m_askpass.holding() || m_running || (current.finished && current.ok))
        return false;
    // The snapshot calls sudo snapper; packages call sudo pacman, and Flatpak is installed with sudo.
    if (m_step == Snapshot)
        return true;
    // Every app: row is a package or a Flatpak; web apps need no sudo.
    return m_step == Apps && std::any_of(m_items.cbegin(), m_items.cend(),
                                         [](const QString &id) { return id.startsWith(QLatin1String("app:")); });
}

void RestoreSteps::givePassword(const QByteArray &password, const std::function<void(bool ok)> &then)
{
    // -k so a remembered sudo can't stand in for the password; it comes on stdin, never argv.
    auto *check = new QProcess(this);
    check->setStandardOutputFile(QProcess::nullDevice());
    check->setStandardErrorFile(QProcess::nullDevice());
    connect(check, &QProcess::finished, this, [this, check, password = QByteArray(password), then](int code, QProcess::ExitStatus status) mutable {
        check->deleteLater();
        const bool ok = status == QProcess::NormalExit && code == 0 && m_askpass.hold(password);
        wipe(password);  // the helper holds it now, or no one does
        then(ok);
    });
    connect(check, &QProcess::errorOccurred, this, [check, then](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            check->deleteLater();
            then(false);
        }
    });
    check->start(QStringLiteral("sudo"), {"-k", "-S", "-p", "", "-v"});
    QByteArray line = password + '\n';
    check->write(line);
    wipe(line);
    check->closeWriteChannel();
}

QString RestoreSteps::journal(const QString &name) const
{
    return m_config.state + QStringLiteral("/journal/") + name;
}

bool RestoreSteps::openPackage(QString *error)
{
    m_package = PackageReader::open(m_index, m_identity);
    *error = m_package.error;
    return m_package.ok();
}

bool RestoreSteps::start(const QString &index, const QStringList &items, QString *error, const QByteArray &identity)
{
    m_identity = identity;
    m_index = QFileInfo(index).absoluteFilePath();
    m_items = items;
    m_picks.clear();
    m_only.clear();
    m_step = Check;
    m_outcomes.clear();
    if (!openPackage(error))
        return false;
    // Its journals keep the files a restore replaced, and its log what the installs said: the owner's only.
    QDir().mkpath(m_config.state);
    for (const QString &folder : {QFileInfo(m_config.state).path(), m_config.state})
        QFile::setPermissions(folder, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    watchState();
    save();
    return true;
}

QString RestoreSteps::sessionIndex() const
{
    QFile file(m_config.state + QStringLiteral("/session.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object().value("index").toString();
}

bool RestoreSteps::resume(const QByteArray &identity)
{
    m_identity = identity;
    QFile file(m_config.state + QStringLiteral("/session.json"));
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject session = QJsonDocument::fromJson(file.readAll()).object();
    watchState();
    m_index = session.value("index").toString();
    m_items.clear();
    for (const QJsonValue &item : session.value("items").toArray())
        m_items << item.toString();
    m_picks.clear();
    const QJsonObject picks = session.value("picks").toObject();
    for (auto it = picks.begin(); it != picks.end(); ++it)
        m_picks.insert(it.key(), it.value().toString());
    m_step = Step(session.value("step").toInt());
    const QJsonObject outcomes = session.value("outcomes").toObject();
    for (auto it = outcomes.begin(); it != outcomes.end(); ++it)
        m_outcomes.insert(it.key().toInt(), outcomeFrom(it.value().toObject()));
    QString error;
    openPackage(&error);  // a moved package shows when its step runs
    return !m_index.isEmpty();
}

void RestoreSteps::save() const
{
    QJsonObject outcomes, picks;
    for (auto it = m_picks.begin(); it != m_picks.end(); ++it)
        picks.insert(it.key(), it.value());
    for (auto it = m_outcomes.begin(); it != m_outcomes.end(); ++it)
        outcomes.insert(QString::number(it.key()), outcomeJson(it.value()));
    QSaveFile file(m_config.state + QStringLiteral("/session.json"));
    file.setDirectWriteFallback(false);
    const QByteArray json = QJsonDocument(QJsonObject{{"index", m_index},
                                                      {"items", QJsonArray::fromStringList(m_items)},
                                                      {"picks", picks},
                                                      {"step", int(m_step)},
                                                      {"outcomes", outcomes}}).toJson();
    if (file.open(QIODevice::WriteOnly) && file.write(json) == json.size())
        file.commit();
}

void RestoreSteps::runWorker(const Work &work, const std::function<void(const Outcome &)> &then)
{
    QThread *thread = QThread::create([this, work, then] {
        QEventLoopLocker locker;
        const Outcome outcome = work();
        QMetaObject::invokeMethod(this, [then, outcome] { then(outcome); }, Qt::QueuedConnection);
    });
    m_threads << thread;
    connect(thread, &QThread::finished, this, [this, thread] {
        m_threads.removeOne(thread);
        thread->deleteLater();
    });
    thread->start();
}

void RestoreSteps::runInBackground(const QString &script, const std::function<void(int)> &then)
{
    // Detached, so an install isn't cut off when the app closes. Its output goes
    // to the step's log, and it leaves its exit code behind when it ends. Sudo
    // has no terminal here, so it asks the app's helper for the held password.
    const QString path = m_config.state + QStringLiteral("/step.sh"), status = m_config.state + QStringLiteral("/step.status");
    QFile::remove(status);
    QFile log(logFile());
    if (log.open(QIODevice::WriteOnly | QIODevice::Truncate))
        log.close();
    watchState();
    emit logChanged();
    QByteArray env = "export GIT_TERMINAL_PROMPT=0\n";
    if (m_askpass.holding() && (m_step == Snapshot || m_step == Apps)) {
        const QString helper = m_config.state + QLatin1Char('/') + QLatin1String(Askpass::helperName);
        QFile::remove(helper);
        QFile::link(m_config.helper, helper);
        env += "export SUDO_ASKPASS=" + quoted(helper).toUtf8() + ' ' + Askpass::socketVariable + '='
               + quoted(m_askpass.socket()).toUtf8() + '\n';
    }
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    const QByteArray body = "#!/bin/bash\nstatus=" + quoted(status).toUtf8() + "\nexec >>" + quoted(logFile()).toUtf8()
        + " 2>&1 </dev/null\n" + env
        + "trap 'code=$?; echo $code > \"$status.tmp\" && mv \"$status.tmp\" \"$status\"' EXIT\n"
        // Stopped by "Skip the rest", it still leaves its exit code behind.
        + "trap 'exit 143' TERM\n" + script.toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(body) != body.size() || !file.commit()) {
        then(-1);
        return;
    }
    auto connection = std::make_shared<QMetaObject::Connection>();
    *connection = connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, [this, status, then, connection] {
        QFile done(status);
        if (!done.open(QIODevice::ReadOnly))
            return;
        const int code = done.readAll().trimmed().toInt();
        done.remove();
        disconnect(*connection);
        m_pid = 0;
        emit logChanged();
        then(code);
    });
    // Detached, it leads a session of its own, so "Skip the rest" can stop it with everything it started.
    if (!QProcess::startDetached(QStringLiteral("bash"), {path}, {}, &m_pid)) {
        disconnect(*connection);
        then(-1);
    }
}

void RestoreSteps::skipRest()
{
    if (!m_running || m_step == Check)
        return;
    m_skip = true;
    if (m_pid <= 0)
        return;
    // The script's whole group, which Qt's detaching made its own, so the command it waits on
    // stops too and it ends at once. Never this app's own group.
    const pid_t group = ::getpgid(pid_t(m_pid));
    if (group > 0 && group != ::getpgrp())
        ::kill(-group, SIGTERM);
    else
        ::kill(pid_t(m_pid), SIGTERM);
}

void RestoreSteps::finishStep(const Outcome &outcome)
{
    Outcome o = outcome;
    o.finished = true;
    if (m_skip.exchange(false)) {
        o.ok = true;
        o.error.clear();
        o.notes << tr("You skipped the rest of this step.");
    }
    m_outcomes.insert(m_step, o);
    m_only.clear();
    m_running = false;
    save();
    DiagnosticLog::info(QStringLiteral("Restore step %1 finished: %2 %3").arg(int(m_step)).arg(o.ok).arg(o.error));
    emit stepFinished(m_step);
}

void RestoreSteps::run()
{
    if (m_running || m_step == Finish || needsPassword())
        return;
    m_running = true;
    m_skip = false;
    const auto done = [this](const Outcome &outcome) { finishStep(outcome); };
    switch (m_step) {
    case Check:
        runWorker([this] { return check(); }, done);
        break;
    case Snapshot:
        runInBackground(QStringLiteral("omarchy-snapshot create\n"), [this](int code) {
            Outcome o;
            o.ok = code == 0;
            if (code == 127)
                o.error = tr("Snapshots aren't set up on this computer, so app installs can't be rolled back.");
            else if (code > 0 && Restore::inSandbox(m_config.cmdline))
                o.error = tr("Omarchy Sandbox has no snapshots, so app installs can't be rolled back.");
            else if (code < 0)
                o.error = tr("The snapshot command couldn't be started.");
            else if (code != 0)
                o.error = tr("The snapshot couldn't be made, so app installs can't be rolled back.");
            // The command's own last words say why.
            if (const QStringList said = log().split('\n', Qt::SkipEmptyParts); code > 0 && !said.isEmpty())
                o.notes << tr("The snapshot command said: %1").arg(said.last().trimmed());
            finishStep(o);
        });
        break;
    case Apps:
    case PluginsThemes:
        runWorker(
            [this] {
                Outcome o;
                const QString script = m_step == Apps ? appsScript(&o) : pluginsThemesScript(&o);
                o.notes.prepend(script);  // carried to the main thread, taken off below
                return o;
            },
            [this, done](const Outcome &prepared) {
                Outcome before = prepared;
                const QString script = before.notes.takeFirst();
                const auto result = [this, done, before] {
                    runWorker([this, before] {
                        Outcome o = m_step == Apps ? appsResult(before) : pluginsThemesResult();
                        o.notes = before.notes + o.notes;
                        o.failed = before.failed + o.failed;
                        o.missingIds = before.missingIds + o.missingIds;
                        o.skipped = before.skipped + o.skipped;
                        o.written += before.written;
                        for (const Replacement &r : before.replacements)
                            if (o.missingIds.contains(QStringLiteral("app:") + r.instead))
                                o.replacements << r;
                        return o;
                    }, done);
                };
                if (script.isEmpty())
                    result();
                else
                    runInBackground(script, [result](int) { result(); });
            });
        break;
    case Settings:
        runWorker([this] { return settings(); }, done);
        break;
    case Personal:
        runWorker([this] {
            return restoreGroups({QStringLiteral("personal")}, QStringLiteral("personal"));
        }, done);
        break;
    case Secrets:
        runWorker([this] {
            if (!m_package.manifest.value("encrypted").toBool()) {
                Outcome o;
                o.ok = true;
                o.notes << tr("This package isn't encrypted, so it holds no secrets.");
                return o;
            }
            Outcome o = restoreGroups({QStringLiteral("secrets"), QStringLiteral("agents"), QStringLiteral("browsers")},
                                      QStringLiteral("secrets"));
            if (o.ok && m_items.contains(QStringLiteral("secret.keyring"))) {
                // The keyring service holds the first login's empty keyring, and outlives a
                // quick log out, so it's restarted to load the restored one now.
                int code = -1;
                output(QStringLiteral("systemctl"), {"--user", "restart", "gnome-keyring-daemon.service"}, &code);
                if (code != 0)
                    o.notes << tr("Your login keyring takes over after the computer restarts.");
                // Omarchy's keyring has no password and is stored as plain text; one with a
                // password of its own starts with this header and stays locked with it.
                const QDir keyrings(m_config.home + QStringLiteral("/.local/share/keyrings"));
                for (const QString &name : keyrings.entryList({QStringLiteral("*.keyring")}, QDir::Files)) {
                    QFile file(keyrings.filePath(name));
                    if (file.open(QIODevice::ReadOnly) && file.read(16) == QByteArray("GnomeKeyring\n\r\0\n", 16)) {
                        o.notes << tr("It has a password of its own: your old computer's login password, unless you changed it. Use that when asked to unlock it.");
                        break;
                    }
                }
            }
            return o;
        }, done);
        break;
    case Finish:
        break;
    }
}

void RestoreSteps::setItems(const QStringList &items)
{
    if (m_running)
        return;
    m_items = items;
    save();
}

void RestoreSteps::next()
{
    const Outcome current = m_outcomes.value(m_step);
    if (m_running || m_step == Finish || !current.finished || !current.ok)
        return;
    m_step = Step(m_step + 1);
    // The password is for the snapshot and the installs; nothing after them calls sudo, and
    // while it's held any program of this user could ask the helper for it.
    if (m_step > Apps)
        m_askpass.forget();
    QFile::remove(logFile());  // what the last step printed isn't this one's
    emit logChanged();
    if (m_step == Finish)
        m_outcomes.insert(Finish, Outcome{true, true, {}, {}, {}, {}, false, {}, 0});
    save();
}

// A step with nothing ticked has nothing to run: it's done, and the restore goes on.
void RestoreSteps::passOver()
{
    if (m_running || m_step < Apps || m_step > Secrets || m_outcomes.value(m_step).finished)
        return;
    m_outcomes.insert(m_step, Outcome{true, true, {}, {tr("Nothing was ticked, so nothing was done.")}, {}, {}, false, {}, 0});
    save();
    emit stepFinished(m_step);
    next();
}

void RestoreSteps::skipSnapshot()
{
    Outcome &o = m_outcomes[Snapshot];
    if (m_step != Snapshot || m_running || !o.finished || o.ok)
        return;
    o.ok = true;
    o.notes << tr("No snapshot was made, so app installs can't be rolled back.");
    next();
}

bool RestoreSteps::pickReplacement(const QString &instead, const QString &name)
{
    const Outcome apps = m_outcomes.value(Apps);
    if (m_running || m_step != Apps
        || std::none_of(apps.replacements.begin(), apps.replacements.end(), [&](const Replacement &r) { return r.instead == instead && r.name == name; }))
        return false;
    m_picks.insert(instead, name);
    m_only = instead;
    m_outcomes.remove(m_step);
    save();
    return true;
}

void RestoreSteps::reopen()
{
    if (m_running || (m_step != Apps && m_step != PluginsThemes) || m_outcomes.value(m_step).missingIds.isEmpty())
        return;
    m_outcomes.remove(m_step);
    save();
}

void RestoreSteps::restoreAnyway()
{
    Outcome &o = m_outcomes[Check];
    if (m_step != Check || m_running || !o.finished || o.ok || !o.inUse)
        return;
    // What was found stays in the report, as something worth knowing rather than something that failed.
    o.ok = true;
    o.error.clear();
    o.notes << tr("Restored onto a computer already in use (%1): what was already here was kept as it was.")
                   .arg(o.failed.join(QLatin1String("; ")));
    o.failed.clear();
    next();
}

// Called from the worker for each file: the window hears at most twenty times a second, and
// at the end. Thousands of updates queued at once kept it from answering.
void RestoreSteps::reportProgress(qint64 done, qint64 total)
{
    if (done < total && m_progressClock.isValid() && m_progressClock.elapsed() < 50)
        return;
    m_progressClock.start();
    QMetaObject::invokeMethod(this, [this, done, total] { emit progress(done, total); }, Qt::QueuedConnection);
}

RestoreSteps::Outcome RestoreSteps::check()
{
    Outcome o;
    QString error;
    if (!openPackage(&error)) {
        o.error = error;
        return o;
    }
    o.error = PackageReader::verify(m_package, [this](qint64 done, qint64 total) {
        reportProgress(done, total);
        return true;
    });
    if (!o.error.isEmpty())
        return o;

    const QString packed = m_package.manifest.value("omarchyVersion").toString();
    const QString here = QString::fromUtf8(output(QStringLiteral("omarchy-version"), {})).trimmed().section('-', 0, 0);
    switch (PackageReader::versionFit(packed, here)) {
    case PackageReader::VersionFit::Refused:
        o.error = tr("This package was made on Omarchy %1, and can't be restored onto Omarchy %2. Both need to be 4.6 or newer 4.x.")
                      .arg(packed.isEmpty() ? tr("an unknown version") : packed, here.isEmpty() ? tr("an unknown version") : here);
        return o;
    case PackageReader::VersionFit::OlderHere:
        o.notes << tr("This package was made on a newer Omarchy (%1), so some of its settings may not apply on %2.").arg(packed, here);
        break;
    case PackageReader::VersionFit::Fits:
        break;
    }

    // Meant for a fresh install (§5.3); one in use is said so, and the user decides.
    const QStringList beyond = SystemFacts::packagesBeyond(QString::fromUtf8(output(QStringLiteral("pacman"), {"-Qqe"})),
                                                           SystemFacts::omarchyPackages(m_config.omarchyPath));
    const bool sandbox = Restore::inSandbox(m_config.cmdline);
    if (sandbox)
        o.notes << tr("This is an Omarchy Sandbox, so ~/Sandbox and the packages it shares from the computer running it aren't counted as signs of use.");
    // Omamove itself and the package being opened are expected here, wherever they were put.
    const QStringList ignore{m_config.helper, m_index, QFileInfo(m_index).absolutePath() + QStringLiteral("/README.txt")};
    const QStringList signs = Restore::usedSigns(m_config.home, beyond, sandbox, ignore);

    const QString from = m_package.manifest.value("home").toString();
    if (!from.isEmpty() && from != m_config.home) {
        m_preview = Restore::preview(m_package, m_items, m_config.home);
        o.notes << tr("Your home folder was %1 and is now %2.").arg(from, m_config.home);
    }
    if (!signs.isEmpty()) {
        o.failed = signs;
        o.inUse = true;
        o.error = tr("This computer is already in use. You can still restore: files already here are kept as they are, "
                     "so the package's copies of them aren't used, and Undo removes only what the restore adds.");
        return o;
    }
    o.ok = true;
    return o;
}

RestoreSteps::Outcome RestoreSteps::restoreGroups(const QStringList &groups, const QString &name, const QString &under,
                                                 const QStringList &replace)
{
    QStringList ids;
    for (const QJsonValue &value : m_package.manifest.value("items").toArray()) {
        const QJsonObject item = value.toObject();
        const QString id = item.value("id").toString();
        // Secrets go by kind, wherever their group is: browser logins and sign-in tokens too.
        const bool secret = item.value("travel").toString() == QLatin1String("secret")
                            || item.value("group").toString() == QLatin1String("secrets");
        if (secret != (name == QLatin1String("secrets")))
            continue;
        if (m_items.contains(id) && (groups.contains(item.value("group").toString()) || groups.contains(id)
                                     || (groups.contains(QStringLiteral("handmade")) && id.startsWith(QLatin1String("handmade.")))))
            ids << id;
    }
    Outcome o;
    if (ids.isEmpty()) {
        o.ok = true;
        return o;
    }
    Restore::Options options;
    options.home = m_config.home;
    options.journal = journal(name);
    options.omarchyConfig = m_config.omarchyPath + QStringLiteral("/config");
    options.skel = m_config.skel;
    options.items = ids;
    options.under = under;
    options.replace = replace;
    options.progress = [this](qint64 done, qint64 total) {
        reportProgress(done, total);
        return !m_skip;
    };
    options.itemDone = [this](const QString &item) {
        QMetaObject::invokeMethod(this, [this, item] { emit itemDone(item); }, Qt::QueuedConnection);
    };
    const Restore::Result result = Restore::restore(m_package, options);
    o.ok = result.status == Restore::Result::Done;
    o.error = result.error;
    o.skipped = result.skipped;
    o.written = result.written;
    return o;
}

namespace {

// What a package's lists may hold. Their names and addresses end up in commands, some run as
// root, so one that could pass for an option (a leading -), leave its folder, or fetch from
// anything but the web is left out, as if the list didn't have it.
bool fits(const QString &value, const QString &pattern)
{
    return QRegularExpression(QStringLiteral("\\A(?:") + pattern + QStringLiteral(")\\z")).match(value).hasMatch();
}
const QString packageName = QStringLiteral("[a-z0-9@_+][a-z0-9@._+-]*");
const QString packageVersion = QStringLiteral("[A-Za-z0-9][A-Za-z0-9._+:~-]*");
const QString flatpakId = QStringLiteral("[A-Za-z0-9_-]+(?:\\.[A-Za-z0-9_-]+)+");
const QString commitHash = QStringLiteral("[0-9a-f]{40,64}");
const QString folderName = QStringLiteral("[A-Za-z0-9][A-Za-z0-9._-]*");

bool validName(const QString &name) { return fits(name, folderName) && !name.contains(QLatin1String("..")); }

bool validLine(const QString &list, const QString &line)
{
    if (list == QLatin1String("flatpak.txt"))
        return fits(line, flatpakId);
    if (list == QLatin1String("packages.txt") || list == QLatin1String("aur.txt"))
        return fits(line, packageName);
    return true;
}

bool validEntry(const QString &list, const QJsonObject &entry)
{
    if (list == QLatin1String("plugins.json") || list == QLatin1String("themes.json")) {
        const QString url = entry.value("url").toString();
        return validName(entry.value("name").toString())
            && (entry.value("kind").toString() != QLatin1String("git") || fits(url, QStringLiteral("(?:https://|ssh://|git@[A-Za-z0-9.-]+:)[^\\s]+")));
    }
    if (list == QLatin1String("webapps.json")) {
        const QString name = entry.value("name").toString(), iconFile = entry.value("iconFile").toString();
        return fits(name, QStringLiteral("[^/\\x00-\\x1f.-][^/\\x00-\\x1f]*"))
            && fits(entry.value("url").toString(), QStringLiteral("https?://[^\\s]+"))
            && (iconFile.isEmpty() || PathSafety::isSafeRelative(iconFile));
    }
    return true;
}

QStringList reportLines(const PackageReader::Package &package, const QString &name)
{
    for (const auto &[file, data] : package.report)
        if (file == name) {
            QStringList lines = QString::fromUtf8(data).split('\n', Qt::SkipEmptyParts);
            lines.removeIf([&](const QString &line) { return !validLine(name, line); });
            return lines;
        }
    return {};
}

QJsonArray reportJson(const PackageReader::Package &package, const QString &name)
{
    for (const auto &[file, data] : package.report)
        if (file == name) {
            QJsonArray kept;
            for (const QJsonValue &value : QJsonDocument::fromJson(data).array())
                if (validEntry(name, value.toObject()))
                    kept << value;
            return kept;
        }
    return {};
}

// The row that ticks a git plugin or theme.
QString choiceId(const QString &kind, const QString &name)
{
    return (kind == QLatin1String("plugins") ? QStringLiteral("plugin:") : QStringLiteral("theme:")) + name;
}

QString desktopFile(const QString &home, const QString &name)
{
    return home + QStringLiteral("/.local/share/applications/") + name + QStringLiteral(".desktop");
}

}

namespace {
// What apps.json says: launcher names, and which packages are system ones (kernels, drivers,
// fonts, libraries). A package packed before that was recorded offers all of its packages.
struct AppsInfo {
    QHash<QString, QString> names, descriptions, versions, urls;
    QSet<QString> system;
    bool isSystem(const QString &package) const { return system.contains(package); }
};
AppsInfo appsInfo(const PackageReader::Package &package)
{
    AppsInfo info;
    for (const QJsonValue &value : reportJson(package, QStringLiteral("apps.json"))) {
        const QJsonObject app = value.toObject();
        const QString name = app.value("package").toString();
        if (!app.value("name").toString().isEmpty())
            info.names.insert(name, app.value("name").toString());
        if (app.value("system").toBool())
            info.system.insert(name);
        if (!app.value("description").toString().isEmpty())
            info.descriptions.insert(name, app.value("description").toString());
        if (fits(app.value("version").toString(), packageVersion))
            info.versions.insert(name, app.value("version").toString());
        if (fits(app.value("url").toString(), QStringLiteral("https?://[^\\s]+")))
            info.urls.insert(name, app.value("url").toString());
    }
    return info;
}
}

namespace {
struct AurPackage {
    QString name, version;
    bool outOfDate = false;
    int votes = 0;
};

// What the AUR answers, or nothing when it can't be reached.
std::optional<QList<AurPackage>> askAur(const QString &path)
{
    int code = -1;
    const QByteArray json = output(QStringLiteral("curl"), {"-fsS", "--proto", "=https", "--max-time", "20",
                                                            QStringLiteral("https://aur.archlinux.org/rpc/v5/") + path}, &code);
    const QJsonObject answer = QJsonDocument::fromJson(json).object();
    if (code != 0 || !answer.value("results").isArray() || answer.value("type").toString() == QLatin1String("error"))
        return std::nullopt;
    QList<AurPackage> found;
    for (const QJsonValue &value : answer.value("results").toArray()) {
        const QJsonObject package = value.toObject();
        const QString name = package.value("Name").toString(), version = package.value("Version").toString();
        if (fits(name, packageName) && fits(version, packageVersion))
            found << AurPackage{name, version, !package.value("OutOfDate").isNull(), package.value("NumVotes").toInt()};
    }
    return found;
}

// The version the AUR has of each of these it has by exactly that name.
std::optional<QHash<QString, QString>> aurVersions(const QStringList &names)
{
    QHash<QString, QString> versions;
    for (qsizetype i = 0; i < names.size(); i += 100) {  // a longer address could be refused
        QStringList asked;
        for (const QString &name : names.mid(i, 100))
            asked << QStringLiteral("arg%5B%5D=") + QString::fromLatin1(QUrl::toPercentEncoding(name));
        const auto found = askAur(QStringLiteral("info?") + asked.join('&'));
        if (!found)
            return std::nullopt;
        for (const AurPackage &package : *found)
            versions.insert(package.name, package.version);
    }
    return versions;
}

bool olderThan(const QString &version, const QString &had)
{
    return !had.isEmpty() && output(QStringLiteral("vercmp"), {version, had}).trimmed().startsWith('-');
}

// The installed packages, and which of these names an installed one stands in for.
QSet<QString> installedOrProvided(const QStringList &names)
{
    QSet<QString> installed = lines(output(QStringLiteral("pacman"), {"-Qq"}));
    if (names.isEmpty())
        return installed;
    int code = -1;
    const QSet<QString> lacking = lines(output(QStringLiteral("pacman"), QStringList{"-T", "--"} + names, &code));
    if (code == 0 || code == 127)  // 127: it named the ones that are lacking
        for (const QString &name : names)
            if (!lacking.contains(name))
                installed.insert(name);
    return installed;
}
}

QStringList RestoreSteps::systemPackages(const PackageReader::Package &package)
{
    const AppsInfo info = appsInfo(package);
    QStringList out;
    for (const QString &name : reportLines(package, QStringLiteral("packages.txt")) + reportLines(package, QStringLiteral("aur.txt")))
        if (info.isSystem(name))
            out << name;
    return out;
}

QString RestoreSteps::changesTo(const PackageReader::Package &package, const QString &kind, const QString &name)
{
    const QString id = QStringLiteral("changes.%1.%2").arg(kind, name);
    for (const QJsonValue &value : package.manifest.value("items").toArray())
        if (value.toObject().value("id").toString() == id)
            return id;
    return {};
}

QSet<QString> RestoreSteps::presentChoices(const PackageReader::Package &package, const QString &home)
{
    QSet<QString> present;
    const QSet<QString> installed = installedOrProvided(reportLines(package, QStringLiteral("aur.txt")));
    const QSet<QString> flatpaks = lines(output(QStringLiteral("flatpak"), {"list", "--app", "--columns=application"}));
    for (const Choice &choice : installChoices(package)) {
        const QString name = choice.id.section(':', 1);
        if ((choice.id.startsWith(QLatin1String("app:")) && (installed.contains(name) || flatpaks.contains(name)))
            || (choice.id.startsWith(QLatin1String("webapp:")) && QFileInfo::exists(desktopFile(home, name)))
            || (choice.id.startsWith(QLatin1String("theme:")) && QFileInfo::exists(home + QStringLiteral("/.config/omarchy/themes/") + name)))
            present.insert(choice.id);
    }
    for (const QJsonValue &value : reportJson(package, QStringLiteral("plugins.json"))) {
        const QString name = value.toObject().value("name").toString();
        if (!name.isEmpty() && QFileInfo::exists(home + QStringLiteral("/.config/omarchy/plugins/") + name))
            present.insert(QStringLiteral("plugin:") + name);
    }
    return present;
}

QList<RestoreSteps::Choice> RestoreSteps::installChoices(const PackageReader::Package &package)
{
    const AppsInfo info = appsInfo(package);
    const QHash<QString, QString> &names = info.names;
    QList<Choice> apps, tools;
    for (const auto &[file, source, detail] : {std::tuple{"packages.txt", "repo", ""}, std::tuple{"aur.txt", "aur", "AUR"},
                                                std::tuple{"flatpak.txt", "flatpak", "Flatpak"}}) {
        const QString parent = QStringLiteral("tools:") + QLatin1String(source);
        QList<Choice> these;
        for (const QString &name : reportLines(package, QLatin1String(file))) {
            // A Flatpak is always an app; without its name, its id says which.
            if (names.contains(name) || QLatin1String(source) == QLatin1String("flatpak"))
                apps << Choice{QStringLiteral("app:") + name, names.value(name, name), QLatin1String(detail), {}, Apps, info.descriptions.value(name)};
            else if (!info.isSystem(name))
                these << Choice{QStringLiteral("app:") + name, name, {}, parent, Apps, info.descriptions.value(name)};
        }
        if (!these.isEmpty())
            tools << Choice{parent, tr("Command-line tools"),
                            QLatin1String(source) == QLatin1String("aur") ? tr("from the AUR") : tr("from the repositories"), {}, Apps}
                  << these;
    }
    std::sort(apps.begin(), apps.end(), [](const Choice &a, const Choice &b) {
        return QString::compare(a.label, b.label, Qt::CaseInsensitive) < 0;
    });
    QList<Choice> choices = apps;
    for (const QJsonValue &value : reportJson(package, QStringLiteral("webapps.json"))) {
        const QString name = value.toObject().value("name").toString();
        if (!name.isEmpty())
            choices << Choice{QStringLiteral("webapp:") + name, name, tr("web app"), {}, Apps};
    }
    choices << tools;
    for (const QJsonValue &value : reportJson(package, QStringLiteral("themes.json"))) {
        const QJsonObject theme = value.toObject();
        if (theme.value("kind").toString() == QLatin1String("git"))
            choices << Choice{QStringLiteral("theme:") + theme.value("name").toString(), theme.value("name").toString(),
                              tr("theme"), {}, PluginsThemes};
    }
    return choices;
}

// Adds the AUR installs to script, and returns the one for m_only. Only a package the AUR has
// by exactly that name is installed: for any other, yay would pick one that says it replaces it
// by itself, and it could be anyone's, or years old. Those are offered to the user instead.
QString RestoreSteps::aurScript(const QSet<QString> &available, QStringList *script, Outcome *o)
{
    const QStringList listed = reportLines(m_package, QStringLiteral("aur.txt"));
    const QSet<QString> installed = installedOrProvided(listed);
    const AppsInfo info = appsInfo(m_package);
    QStringList wanted, asked;
    for (const QString &name : listed)
        if (!installed.contains(name) && m_items.contains(QStringLiteral("app:") + name)) {
            wanted << name;
            asked << name;
            if (m_picks.contains(name))
                asked << m_picks.value(name);
        }
    if (wanted.isEmpty())
        return {};
    const auto versions = aurVersions(asked);
    QString only;
    for (const QString &name : std::as_const(wanted)) {
        const QString had = info.versions.value(name);
        QString install = name;
        // One the repositories have by now comes from there.
        if (!available.contains(name)) {
            if (!versions) {
                o->failed << tr("%1 wasn't installed: the AUR couldn't be reached to look for it.").arg(name);
                o->missingIds << QStringLiteral("app:") + name;
                continue;
            }
            if (!versions->contains(name)) {
                QList<AurPackage> found = askAur(QStringLiteral("search/%1?by=provides").arg(QString::fromLatin1(QUrl::toPercentEncoding(name))))
                                              .value_or(QList<AurPackage>());
                std::sort(found.begin(), found.end(), [](const AurPackage &a, const AurPackage &b) {
                    return std::tuple(a.outOfDate, -a.votes, a.name) < std::tuple(b.outOfDate, -b.votes, b.name);
                });
                for (const AurPackage &package : found.mid(0, 5))
                    o->replacements << Replacement{name, package.name, package.version,
                                                   olderThan(package.version, had) ? had : QString(), package.outOfDate};
                install = m_picks.value(name);
                if (install.isEmpty() || !versions->contains(install)) {
                    const QString what = had.isEmpty() ? name : name + QLatin1Char(' ') + had;
                    o->failed << (info.urls.contains(name)
                                      ? tr("%1 isn't in the AUR, so it wasn't installed. It may come from its own website: %2").arg(what, info.urls.value(name))
                                      : tr("%1 isn't in the AUR, so it wasn't installed. It may come from its own website.").arg(what));
                    o->missingIds << QStringLiteral("app:") + name;
                    continue;
                }
            } else if (olderThan(versions->value(name), had)) {
                o->notes << tr("The AUR has %1 %2, which is older than the %3 you had.").arg(name, versions->value(name), had);
            }
        }
        const QString line = QStringLiteral("omarchy-pkg-aur-add ") + quoted(install) + QStringLiteral(" || true");
        *script << line;
        if (name == m_only)
            only = line + '\n';
    }
    return only;
}

QString RestoreSteps::appsScript(Outcome *o)
{
    // Already installed is left be; a package the repositories don't have is
    // listed, since one missing name would stop pacman installing any of them.
    const QSet<QString> installed = lines(output(QStringLiteral("pacman"), {"-Qq"}));
    const QSet<QString> available = lines(output(QStringLiteral("pacman"), {"-Slq"}));
    QStringList script, repo;
    if (m_items.contains(QStringLiteral("reinstall.repo")))
        for (const QString &name : reportLines(m_package, QStringLiteral("packages.txt"))) {
            if (installed.contains(name) || !m_items.contains(QStringLiteral("app:") + name))
                continue;
            if (available.contains(name))
                repo << quoted(name);
            else {
                o->failed << tr("%1 isn't in the package repositories.").arg(name);
                o->missingIds << QStringLiteral("app:") + name;
            }
        }
    // pacman installs all of them or none: one it refuses (say, a conflict it may not
    // resolve on its own) would stop the rest, so then each goes on its own.
    if (repo.size() == 1)
        script << QStringLiteral("omarchy-pkg-add ") + repo.first();
    else if (!repo.isEmpty())
        script << QStringLiteral("omarchy-pkg-add %1 || for name in %1; do omarchy-pkg-add \"$name\" || true; done").arg(repo.join(' '));
    if (m_items.contains(QStringLiteral("reinstall.aur"))) {
        const QString only = aurScript(available, &script, o);
        if (!m_only.isEmpty())
            return only;
    }
    if (m_items.contains(QStringLiteral("reinstall.flatpak"))) {
        const QSet<QString> flatpaks = lines(output(QStringLiteral("flatpak"), {"list", "--app", "--columns=application"}));
        QStringList wanted;
        for (const QString &id : reportLines(m_package, QStringLiteral("flatpak.txt")))
            if (!flatpaks.contains(id) && m_items.contains(QStringLiteral("app:") + id))
                wanted << quoted(id);
        if (!wanted.isEmpty())
            // As root, like the packages, so the password given in the app covers it too.
            script << QStringLiteral("sudo flatpak install -y --noninteractive flathub -- ") + wanted.join(' ') + QStringLiteral(" || true");
    }
    if (m_items.contains(QStringLiteral("reinstall.webapps"))) {
        // The icons first, so each launcher finds its own rather than fetching one. Only icons:
        // the installs after them run with the password, so nothing else may land before them.
        const Outcome icons = restoreGroups({QStringLiteral("reinstall.webapps")}, QStringLiteral("apps"),
                                            QStringLiteral(".local/share/icons/"));
        o->skipped += icons.skipped;
        o->written += icons.written;
        for (const QJsonValue &value : reportJson(m_package, QStringLiteral("webapps.json"))) {
            const QJsonObject app = value.toObject();
            const QString name = app.value("name").toString(), iconFile = app.value("iconFile").toString();
            if (name.isEmpty() || QFileInfo::exists(desktopFile(m_config.home, name))
                || !m_items.contains(QStringLiteral("webapp:") + name))
                continue;
            QString icon = app.value("icon").toString();
            if (QDir::isAbsolutePath(icon))
                icon = iconFile.isEmpty() ? QString() : m_config.home + '/' + iconFile;
            script << QStringLiteral("omarchy-webapp-install %1 %2 %3 || true")
                          .arg(quoted(name), quoted(app.value("url").toString()), quoted(icon));
        }
    }
    return script.isEmpty() ? QString() : script.join('\n') + '\n';
}

// After "Skip the rest of this step", what isn't there was cut short by the user, not failed.
void RestoreSteps::missing(Outcome *o, const QString &failure, const QString &name, const QString &id) const
{
    o->missingIds << id;
    if (m_skip)
        o->notes << tr("%1 wasn't added: you skipped the rest of this step.").arg(name);
    else
        o->failed << failure;
}

RestoreSteps::Outcome RestoreSteps::appsResult(const Outcome &before)
{
    Outcome o;
    const QSet<QString> installed = lines(output(QStringLiteral("pacman"), {"-Qq"}));
    const QSet<QString> available = lines(output(QStringLiteral("pacman"), {"-Slq"}));
    if (m_items.contains(QStringLiteral("reinstall.repo")))
        for (const QString &name : reportLines(m_package, QStringLiteral("packages.txt")))
            if (!installed.contains(name) && available.contains(name) && m_items.contains(QStringLiteral("app:") + name))
                missing(&o, tr("%1 couldn't be installed.").arg(name), name, QStringLiteral("app:") + name);
    if (m_items.contains(QStringLiteral("reinstall.aur"))) {
        const QStringList listed = reportLines(m_package, QStringLiteral("aur.txt"));
        const QSet<QString> here = installedOrProvided(listed);
        for (const QString &name : listed) {
            const QString id = QStringLiteral("app:") + name, wanted = m_picks.value(name, name);
            if (!here.contains(name) && !here.contains(wanted) && m_items.contains(id) && !before.missingIds.contains(id))
                missing(&o, tr("%1 couldn't be installed.").arg(wanted), wanted, id);
        }
    }
    if (m_items.contains(QStringLiteral("reinstall.flatpak"))) {
        const QSet<QString> flatpaks = lines(output(QStringLiteral("flatpak"), {"list", "--app", "--columns=application"}));
        for (const QString &id : reportLines(m_package, QStringLiteral("flatpak.txt")))
            if (!flatpaks.contains(id) && m_items.contains(QStringLiteral("app:") + id))
                missing(&o, tr("%1 couldn't be installed.").arg(id), id, QStringLiteral("app:") + id);
    }
    if (m_items.contains(QStringLiteral("reinstall.webapps")))
        for (const QJsonValue &value : reportJson(m_package, QStringLiteral("webapps.json"))) {
            const QString name = value.toObject().value("name").toString();
            if (!name.isEmpty() && !QFileInfo::exists(desktopFile(m_config.home, name))
                && m_items.contains(QStringLiteral("webapp:") + name))
                missing(&o, tr("The web app %1 couldn't be added.").arg(name), name, QStringLiteral("webapp:") + name);
        }
    const QStringList system = systemPackages(m_package);
    if (!system.isEmpty())
        o.notes << tr("Not installed, as they're kernels, drivers, firmware, fonts or libraries: %1. A new install sets up its own "
                      "for its hardware, and libraries come with the apps that need them. Add any you still want with omarchy-pkg-add.")
                       .arg(system.join(QLatin1String(", ")));
    o.ok = true;  // what didn't install is listed, and the restore goes on
    return o;
}

QString RestoreSteps::pluginsThemesScript(Outcome *o)
{
    // Plugins run unsandboxed in the shell, so only the ones the user ticked,
    // under Omarchy's warning in the window, are added. --yes stands for that
    // tick; it adds a plugin without switching it on, which switchOnPlugins does.
    // Installing a theme also switches to it, so the one in use is put back after.
    QStringList script{QStringLiteral("before=$(cat \"$HOME/.local/state/omarchy/current/theme.name\" 2>/dev/null)")};
    bool any = false;
    for (const auto &[kind, file] : {std::pair{QStringLiteral("plugins"), QStringLiteral("plugins.json")},
                                     std::pair{QStringLiteral("themes"), QStringLiteral("themes.json")}}) {
        if (!m_items.contains(QStringLiteral("reinstall.") + kind))
            continue;
        for (const QJsonValue &value : reportJson(m_package, file)) {
            const QJsonObject source = value.toObject();
            const QString name = source.value("name").toString(), how = source.value("kind").toString();
            const QString folder = m_config.home + QStringLiteral("/.config/omarchy/") + kind + '/' + name;
            if (how == QLatin1String("git") && !source.value("url").toString().isEmpty()) {
                if (QFileInfo::exists(folder))
                    continue;
                if (!m_items.contains(choiceId(kind, name)))
                    continue;
                // One the user changed goes back to the version they changed: over a newer one, their
                // files could undo its fixes or not fit it at all.
                const QString commit = source.value("commit").toString();
                const QString back = !changesTo(m_package, kind, name).isEmpty() && fits(commit, commitHash)
                    ? QStringLiteral(" && git -C %1 -c core.hooksPath=/dev/null reset --quiet --hard %2").arg(quoted(folder), commit) : QString();
                script << (kind == QLatin1String("plugins") ? QStringLiteral("omarchy-plugin-add ") : QStringLiteral("omarchy-theme-install "))
                              + quoted(source.value("url").toString())
                              + (kind == QLatin1String("plugins") ? QStringLiteral(" --yes") : QString()) + back + QStringLiteral(" || true");
                any = true;
            } else if (how == QLatin1String("link")) {
                o->notes << tr("%1 was a link to %2 on the old computer, so it can't be brought.").arg(name, source.value("target").toString());
            } else if (how == QLatin1String("package")) {
                o->notes << tr("%1 comes with an installed package, so it arrives with the apps.").arg(name);
            }
        }
    }
    script << QStringLiteral("[ -n \"$before\" ] && omarchy-theme-set \"$before\"");
    return any ? script.join('\n') + '\n' : QString();
}

RestoreSteps::Outcome RestoreSteps::pluginsThemesResult()
{
    Outcome o;
    QStringList files{QStringLiteral("handmade")}, changed;
    for (const auto &[kind, file] : {std::pair{QStringLiteral("plugins"), QStringLiteral("plugins.json")},
                                     std::pair{QStringLiteral("themes"), QStringLiteral("themes.json")}}) {
        if (!m_items.contains(QStringLiteral("reinstall.") + kind))
            continue;
        for (const QJsonValue &value : reportJson(m_package, file)) {
            const QJsonObject source = value.toObject();
            const QString name = source.value("name").toString();
            const QString rel = QStringLiteral(".config/omarchy/") + kind + '/' + name + '/', folder = m_config.home + '/' + rel;
            // The user's own changes, over the version they were made on and no other.
            if (const QString changes = changesTo(m_package, kind, name);
                !changes.isEmpty() && m_items.contains(choiceId(kind, name)) && QFileInfo::exists(folder)) {
                const auto at = [&](const QString &what) {
                    return QString::fromUtf8(output(QStringLiteral("git"), {"-C", folder, "rev-parse", what})).trimmed();
                };
                const QString here = at(QStringLiteral("HEAD"));
                if (!here.isEmpty() && here == source.value("commit").toString()) {
                    files << changes;
                    changed << rel;
                    if (at(QStringLiteral("@{upstream}")) != here)
                        o.notes << tr("%1 is at the version you changed, not its newest one.").arg(name);
                } else {
                    o.notes << tr("Your changes to %1 weren't used, because the version you changed is no longer there to download. They're still in the package.").arg(name);
                }
            }
            if (source.value("kind").toString() != QLatin1String("git")
                || QFileInfo::exists(m_config.home + QStringLiteral("/.config/omarchy/") + kind + '/' + name))
                continue;
            // An unticked one says so on its own row, so only a ticked one that didn't arrive is listed.
            if (m_items.contains(choiceId(kind, name)))
                missing(&o, tr("%1 couldn't be added from %2.").arg(name, source.value("url").toString()), name, choiceId(kind, name));
        }
    }
    // Made by hand: copied from the package, after the installs, which replace a folder of the same name.
    const Outcome made = restoreGroups(files, QStringLiteral("plugins-themes"), {}, changed);
    o.ok = made.ok;
    o.error = made.error;
    o.skipped = made.skipped;
    o.written = made.written;
    switchOnPlugins(&o);
    return o;
}

// The plugins ticked here go back on as they were on the old computer: on the bar, in
// their section after the widget before them, or elsewhere. One on already stays put.
// shortcut: Undo removes a plugin's folder but leaves its entry in the shell's settings,
// which the shell skips; take it out too if that's ever shown.
void RestoreSteps::switchOnPlugins(Outcome *o) const
{
    const QString pluginsFolder = m_config.home + QStringLiteral("/.config/omarchy/plugins/");
    QFile shellFile(m_config.home + QStringLiteral("/.config/omarchy/shell.json"));
    const QByteArray shell = shellFile.open(QIODevice::ReadOnly) ? shellFile.readAll() : QByteArray();
    const QString widgetId = QStringLiteral("[A-Za-z0-9_][A-Za-z0-9._-]*");
    const QStringList sections{"left", "centerBegin", "center", "centerEnd", "tray", "right"};
    bool rescanned = false;
    for (const QJsonValue &value : reportJson(m_package, QStringLiteral("bar.json"))) {
        const QJsonObject place = value.toObject();
        const QString folder = place.value("folder").toString(), id = place.value("id").toString();
        const QString section = place.value("section").toString(), after = place.value("after").toString();
        if (!validName(folder) || !fits(id, widgetId) || !QFileInfo::exists(pluginsFolder + folder)
            || shell.contains(QStringLiteral("\"%1\"").arg(id).toUtf8()))
            continue;
        if (!m_items.contains(choiceId(QStringLiteral("plugins"), folder)) && !m_items.contains(QStringLiteral("handmade.plugins.") + folder))
            continue;
        if (!rescanned) {
            output(QStringLiteral("omarchy-shell"), {"shell", "rescanPlugins"});
            rescanned = true;
        }
        QStringList arguments{id};
        if (sections.contains(section))
            arguments << QStringLiteral("--section") << section;
        int code = -1;
        if (fits(after, widgetId))
            output(QStringLiteral("omarchy-plugin-enable"), arguments + QStringList{QStringLiteral("--after"), after}, &code);
        // The widget it followed may not be on this bar; then it goes at the section's end.
        if (code != 0)
            output(QStringLiteral("omarchy-plugin-enable"), arguments, &code);
        if (code != 0)
            o->notes << tr("%1 was added, but couldn't be switched on. Switch it on with: omarchy plugin enable %1").arg(id);
    }
}

namespace {
const QStringList settingsGroups{"omarchy", "apps", "agents", "browsers", "other"};
}

QHash<QString, Restore::Changes> RestoreSteps::settingsChanges() const
{
    Restore::Options options;
    options.home = m_config.home;
    options.omarchyConfig = m_config.omarchyPath + QStringLiteral("/config");
    options.skel = m_config.skel;
    for (const QJsonValue &value : m_package.manifest.value("items").toArray()) {
        const QJsonObject item = value.toObject();
        if (item.value("travel").toString() != QLatin1String("secret") && settingsGroups.contains(item.value("group").toString()))
            options.items << item.value("id").toString();
    }
    return Restore::changes(m_package, options);
}

RestoreSteps::Outcome RestoreSteps::settings()
{
    // Only errors the new settings bring count; ones already there are not ours (§11a).
    // Hyprland checks its config in a process of its own: `hyprctl configerrors` stays empty
    // for Lua errors in Hyprland 0.57, while the running session shows them.
    const auto errors = [] { return hyprlandErrors(output(QStringLiteral("Hyprland"), {"--verify-config"})); };
    const QSet<QString> before = errors();
    Outcome o = restoreGroups(settingsGroups, QStringLiteral("settings"));
    if (!o.ok)
        return o;
    // The old computer's theme, once its files are here: built in, or added in step 4.
    // shortcut: Undo doesn't switch the theme back; record the one before if that's wanted.
    const QString theme = m_package.manifest.value("theme").toString();
    if (validName(theme) && m_items.contains(QStringLiteral("omarchy.state"))) {
        int code = -1;
        if (QFileInfo::exists(m_config.home + QStringLiteral("/.config/omarchy/themes/") + theme)
            || QFileInfo::exists(m_config.omarchyPath + QStringLiteral("/themes/") + theme))
            output(QStringLiteral("omarchy-theme-set"), {theme}, &code);
        if (code != 0)
            o.notes << tr("The theme %1 couldn't be switched on. Pick it, or another, with Super+Ctrl+T.").arg(theme);
    }
    // The old computer's icon set, drawn in the theme's colors; its own icon drawings came with the settings.
    const QString iconSet = m_package.manifest.value("iconSet").toString();
    if (validName(iconSet) && m_items.contains(QStringLiteral("omarchy.state"))) {
        int code = -1;
        output(QStringLiteral("omarchy-icons-set"), {iconSet}, &code);
        if (code != 0)
            o.notes << tr("The icon set %1 couldn't be picked. Pick it, or another, under Appearance > Icons in the Omarchy menu.").arg(iconSet);
    }
    output(QStringLiteral("hyprctl"), {"reload"});
    const QSet<QString> fresh = errors() - before;
    QStringList found(fresh.begin(), fresh.end());
    found.sort();
    const QString shellFile = m_config.home + QStringLiteral("/.config/omarchy/shell.json");
    QFile shell(shellFile);
    if (shell.exists() && (!shell.open(QIODevice::ReadOnly) || QJsonDocument::fromJson(shell.readAll()).isNull()))
        found << tr("The shell's settings file isn't valid JSON.");
    int code = 0;
    output(QStringLiteral("omarchy-shell"), {"shell", "ping"}, &code);
    if (code != 0)
        found << tr("The Omarchy shell didn't answer after the settings changed.");
    // Listed with the offer to take the step back; going on with them is the user's call.
    if (!found.isEmpty()) {
        o.failed = found;
        o.notes << tr("The restored settings brought errors. Take this step back to return to the settings from before.");
    }
    return o;
}

Restore::UndoResult RestoreSteps::revertSettings()
{
    const Restore::UndoResult undone = Restore::undo(journal(QStringLiteral("settings")), m_config.home);
    if (m_step == Settings && !m_running) {
        output(QStringLiteral("hyprctl"), {"reload"});
        Outcome &o = m_outcomes[Settings];
        o.failed.clear();
        o.notes << tr("The settings were taken back, so this computer keeps its own.");
        save();
    }
    return undone;
}

Restore::UndoResult RestoreSteps::undoAll()
{
    Restore::UndoResult all;
    for (const QString &name : journals) {
        const Restore::UndoResult undone = Restore::undo(journal(name), m_config.home);
        all.putBack += undone.putBack;
        all.removed += undone.removed;
        all.kept += undone.kept;
    }
    if (all.kept.isEmpty()) {
        QFile::remove(m_config.state + QStringLiteral("/session.json"));
        QFile::remove(m_config.state + QStringLiteral("/step.sh"));
    }
    return all;
}
