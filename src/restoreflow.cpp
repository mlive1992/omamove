#include "restoreflow.h"
#include <QJsonObject>
#include <QLocale>
#include <QSaveFile>
#include <QDesktopServices>

#include "age.h"
#include "filepicker.h"
#include "secret.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QEventLoopLocker>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QThread>
#include <QUrl>

namespace {

RestoreSteps::Config configFor(const QString &home, const QString &omarchyPath, const QString &skel)
{
    RestoreSteps::Config config;
    config.home = home.isEmpty() ? QDir::homePath() : home;
    config.state = config.home + QStringLiteral("/.local/state/omamove/restore");
    config.omarchyPath = !omarchyPath.isEmpty() ? omarchyPath
                                                : qEnvironmentVariable("OMARCHY_PATH", QStringLiteral("/usr/share/omarchy"));
    if (!skel.isEmpty())
        config.skel = skel;
    return config;
}

// The reinstall lists, by the item id that opts in to each and the report file that holds it.
struct List {
    const char *id;
    const char *file;
    const char *label;
    RestoreSteps::Step step;
};
const List lists[] = {
    {"reinstall.repo", "packages.txt", QT_TR_NOOP("Packages from the repositories"), RestoreSteps::Apps},
    {"reinstall.aur", "aur.txt", QT_TR_NOOP("Packages from the AUR"), RestoreSteps::Apps},
    {"reinstall.flatpak", "flatpak.txt", QT_TR_NOOP("Flatpak apps"), RestoreSteps::Apps},
    {"reinstall.webapps", "webapps.json", QT_TR_NOOP("Web apps"), RestoreSteps::Apps},
    {"reinstall.plugins", "plugins.json", QT_TR_NOOP("Plugins from git"), RestoreSteps::PluginsThemes},
    {"reinstall.themes", "themes.json", QT_TR_NOOP("Themes from git"), RestoreSteps::PluginsThemes},
};

int listCount(const PackageReader::Package &package, const char *file)
{
    for (const auto &[name, data] : package.report) {
        if (name != QLatin1String(file))
            continue;
        if (name.endsWith(QLatin1String(".json")))
            return int(QJsonDocument::fromJson(data).array().size());
        return int(QString::fromUtf8(data).split('\n', Qt::SkipEmptyParts).size());
    }
    return 0;
}

RestoreSteps::Step stepOf(const QJsonObject &item)
{
    const QString group = item.value("group").toString(), id = item.value("id").toString();
    if (group == QLatin1String("personal"))
        return RestoreSteps::Personal;
    if (group == QLatin1String("secrets") || item.value("travel").toString() == QLatin1String("secret"))
        return RestoreSteps::Secrets;
    if (id.startsWith(QLatin1String("handmade.")))
        return RestoreSteps::PluginsThemes;
    if (id == QLatin1String("reinstall.webapps"))
        return RestoreSteps::Apps;
    if (QStringList{"omarchy", "apps", "agents", "browsers", "other"}.contains(group))
        return RestoreSteps::Settings;
    return RestoreSteps::Finish;  // nothing a step restores
}

}

RestoreFlow::RestoreFlow(FilePicker *picker, const QString &home, const QString &omarchyPath, const QString &skel,
                         QObject *parent)
    : QObject(parent), m_picker(picker), m_steps(configFor(home, omarchyPath, skel))
{
    m_state = configFor(home, omarchyPath, skel).state;
    m_home = configFor(home, omarchyPath, skel).home;
    if (m_picker)
        connect(m_picker, &FilePicker::openSelected, this, [this](const QUrl &url) { openPath(url.toLocalFile()); });
    connect(&m_steps, &RestoreSteps::stepFinished, this, &RestoreFlow::changed);
    connect(&m_steps, &RestoreSteps::logChanged, this, &RestoreFlow::logChanged);
    connect(&m_steps, &RestoreSteps::progress, this, [this](qint64 done, qint64 total) {
        m_done = done;
        m_total = total;
        emit progressChanged();
    });
    connect(&m_steps, &RestoreSteps::itemDone, this, [this](const QString &item) {
        m_doneItems << item;
        emit doneItemsChanged();
    });
}

bool RestoreFlow::canResume() const
{
    return !m_active && QFile::exists(m_state + QStringLiteral("/session.json"));
}

QString RestoreFlow::resumeName() const
{
    QFile file(m_state + QStringLiteral("/session.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QFileInfo(QJsonDocument::fromJson(file.readAll()).object().value("index").toString()).completeBaseName();
}

QVariantMap RestoreFlow::lastRestore() const
{
    QFile file(m_state + QStringLiteral("/session.json"));
    if (m_active || !file.open(QIODevice::ReadOnly))
        return {};
    const QJsonObject session = QJsonDocument::fromJson(file.readAll()).object();
    return {{"name", QFileInfo(session.value("index").toString()).completeBaseName()},
            {"date", QFileInfo(file).lastModified()},
            {"finished", session.value("step").toInt() == RestoreSteps::Finish}};
}

void RestoreFlow::skipRest()
{
    m_steps.skipRest();
}

QString RestoreFlow::writeReport() const
{
    const QStringList titles{tr("Open & check"), tr("Safety snapshot"), tr("Apps"), tr("Plugins & themes"),
                             tr("Settings"), tr("Personal files"), tr("Secrets")};
    QStringList lines{tr("Omamove restore of %1").arg(packageName()),
                      QLocale().toString(QDateTime::currentDateTime(), QLocale::LongFormat), QString()};
    const auto list = [&](const QString &heading, const QStringList &items) {
        if (items.isEmpty())
            return;
        lines << QStringLiteral("  ") + heading;
        for (const QString &item : items)
            lines << QStringLiteral("    ") + item;
    };
    for (int step = RestoreSteps::Check; step < RestoreSteps::Finish; ++step) {
        const RestoreSteps::Outcome o = m_steps.outcome(RestoreSteps::Step(step));
        lines << QStringLiteral("%1. %2: %3").arg(step + 1).arg(titles[step],
                 !o.finished ? tr("not run") : o.ok ? tr("done") : tr("stopped"));
        if (!o.error.isEmpty())
            lines << QStringLiteral("  ") + o.error;
        if (o.written > 0)
            lines << QStringLiteral("  ") + tr("%Ln files written", nullptr, o.written);
        list(tr("Worth knowing:"), o.notes);
        list(tr("Couldn't be done:"), o.failed);
        QStringList skipped;
        for (const Restore::Skip &skip : o.skipped)
            skipped << skip.path + QStringLiteral(": ") + skip.reason;
        list(tr("Not copied, and why:"), skipped);
        lines << QString();
    }
    const QString path = m_state + QStringLiteral("/report.txt");
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    const QByteArray data = lines.join('\n').toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        return {};
    return path;
}

void RestoreFlow::openReport()
{
    const QString path = writeReport();
    if (!path.isEmpty())
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

void RestoreFlow::open()
{
    if (m_picker)
        m_picker->openPackage();
}

void RestoreFlow::openPath(const QString &path)
{
    if (m_steps.running())
        return;
    if (Age::isEncrypted(path)) {
        // Nothing inside can be read until the password unlocks the package's key.
        m_lockedIndex = QFileInfo(path).absoluteFilePath();
        m_resuming = false;
        m_active = true;
        m_openError.clear();
        m_passwordError.clear();
        emit changed();
        return;
    }
    begin(path, {});
}

void RestoreFlow::begin(const QString &path, const QByteArray &identity)
{
    m_present.clear();
    m_presentStep = -1;
    m_sizes.clear();
    m_paths.clear();
    QString error;
    if (!m_steps.start(path, {}, &error, identity)) {
        m_active = false;
        m_openError = error;
        emit changed();
        return;
    }
    // Everything the package holds starts ticked, except what was made for the
    // old computer's hardware, such as its monitors (§5.2), and sign-ins: an
    // agent's token or a browser's cookies are safer signed into again, so
    // they come back only when ticked. Keys and the keyring are in Secrets' own group.
    const PackageReader::Package package = m_steps.package();
    QStringList items;
    for (const QJsonValue &value : package.manifest.value("items").toArray()) {
        const QJsonObject item = value.toObject();
        const bool signIn = item.value("travel").toString() == QLatin1String("secret")
                            && item.value("group").toString() != QLatin1String("secrets");
        // A plugin made by hand runs code in the shell like one from git, so it waits for the tick too.
        const QString id = item.value("id").toString();
        if (!item.value("hardware").toBool() && !signIn && !id.startsWith(QLatin1String("handmade.plugins.")))
            items << id;
    }
    for (const RestoreSteps::Choice &choice : RestoreSteps::installChoices(package))
        if (!choice.id.startsWith(QLatin1String("tools:")))
            items << choice.id;
    for (const List &list : lists)
        if (listCount(package, list.file) > 0 && !items.contains(QLatin1String(list.id)))
            items << QLatin1String(list.id);
    m_steps.setItems(items);
    m_active = true;
    m_openError.clear();
    m_undone.clear();
    run();
}

void RestoreFlow::resume()
{
    m_present.clear();
    m_sizes.clear();
    m_paths.clear();
    m_presentStep = -1;
    if (m_active)
        return;
    const QString index = m_steps.sessionIndex();
    if (Age::isEncrypted(index)) {
        // The password is asked again: it's never written down (§5.2).
        m_lockedIndex = index;
        m_resuming = true;
        m_active = true;
        m_passwordError.clear();
        emit changed();
        return;
    }
    if (!m_steps.resume())
        return;
    m_active = true;
    m_openError.clear();
    m_undone.clear();
    emit changed();
    runIfNothingToChoose();
}

void RestoreFlow::unlock(const QString &password)
{
    if (m_lockedIndex.isEmpty() || m_unlocking)
        return;
    m_unlocking = true;
    m_passwordError.clear();
    emit changed();
    // age's password check takes about a second, so it runs off the window's thread.
    QThread *thread = QThread::create([this, key = m_lockedIndex + QStringLiteral(".key"), password] {
        QEventLoopLocker locker;
        QString error;
        QByteArray identity = Age::unlock(key, password, &error);
        QMetaObject::invokeMethod(this, [this, identity, error]() mutable {
            m_unlocking = false;
            if (identity.isEmpty()) {
                m_passwordError = error;
                emit changed();
                return;
            }
            const QString index = m_lockedIndex;
            m_lockedIndex.clear();
            if (m_resuming) {
                m_sizes.clear();
                m_paths.clear();
                m_steps.resume(identity);
                m_undone.clear();
                emit changed();
                runIfNothingToChoose();
            } else {
                begin(index, identity);
            }
            wipe(identity);
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

// While a package waits for its password, the steps still hold the one before it: they stay put.
void RestoreFlow::run()
{
    if (needsPassword())
        return;
    m_done = m_total = 0;
    m_doneItems.clear();
    emit progressChanged();
    emit doneItemsChanged();
    m_steps.run();
    emit changed();
}

void RestoreFlow::giveSudoPassword(const QString &password)
{
    if (m_sudoChecking || password.isEmpty())
        return;
    m_sudoChecking = true;
    m_sudoError.clear();
    emit changed();
    QByteArray bytes = password.toUtf8();
    m_steps.givePassword(bytes, [this](bool ok) {
        m_sudoChecking = false;
        if (ok)
            m_steps.run();
        else
            m_sudoError = tr("That password didn't work. It's the one you use for sudo.");
        emit changed();
    });
    wipe(bytes);
}

void RestoreFlow::next()
{
    if (needsPassword())
        return;
    m_steps.next();
    emit changed();
    runIfNothingToChoose();
}

void RestoreFlow::passOver()
{
    if (needsPassword())
        return;
    m_steps.passOver();
    emit changed();
    runIfNothingToChoose();
}

void RestoreFlow::installInstead(const QString &instead, const QString &name)
{
    if (needsPassword() || !m_steps.pickReplacement(instead, name))
        return;
    if (needsSudo())
        emit changed();
    else
        run();
}

void RestoreFlow::retryMissing()
{
    if (needsPassword())
        return;
    m_steps.reopen();
    // After a restart the sudo password is asked first; the window's button then runs the step.
    if (needsSudo())
        emit changed();
    else
        run();
}

void RestoreFlow::restoreAnyway()
{
    if (needsPassword())
        return;
    m_steps.restoreAnyway();
    emit changed();
    runIfNothingToChoose();
}

void RestoreFlow::skipSnapshot()
{
    if (needsPassword())
        return;
    m_steps.skipSnapshot();
    emit changed();
    runIfNothingToChoose();
}

void RestoreFlow::runIfNothingToChoose()
{
    // Reaching Apps or Plugins & themes: what this computer already has isn't offered, whatever its
    // Omarchy installs by default, so it's unticked here and listed under one row of its own.
    const int current = m_steps.step();
    if ((current == RestoreSteps::Apps || current == RestoreSteps::PluginsThemes) && m_presentStep != current
        && !m_steps.outcome(m_steps.step()).finished) {
        // shortcut: pacman -Qq and flatpak list run on the GUI thread, a fraction of a second; move them to a worker if that shows.
        m_present = RestoreSteps::presentChoices(m_steps.package(), m_home);
        m_presentStep = current;
        // Only this step's own rows: by Plugins & themes, the web apps Apps just added are here too.
        const QStringList mine = current == RestoreSteps::Apps ? QStringList{"app:", "webapp:"} : QStringList{"theme:", "plugin:"};
        QStringList items = m_steps.items();
        items.removeIf([&](const QString &id) {
            return m_present.contains(id) && std::any_of(mine.begin(), mine.end(), [&](const QString &p) { return id.startsWith(p); });
        });
        m_steps.setItems(items);
        emit changed();
    }
    // Read on reaching the step, since the ones before it write files too; a tick only adds it up again.
    // shortcut: one look at each file on the GUI thread, a fraction of a second; move it to a worker if that shows.
    m_changes = current == RestoreSteps::Settings && !m_steps.outcome(m_steps.step()).finished
        ? m_steps.settingsChanges() : QHash<QString, Restore::Changes>();
    if (!m_changes.isEmpty())
        emit changed();
    // A step with nothing to tick has nothing to wait for, except the snapshot,
    // which asks for the password and so starts when the user says.
    const int step = m_steps.step();
    if (step != RestoreSteps::Snapshot && step != RestoreSteps::Finish && !m_steps.outcome(m_steps.step()).finished
        && checklist().isEmpty())
        run();
}

void RestoreFlow::revertSettings()
{
    m_steps.revertSettings();
    emit changed();
}

void RestoreFlow::setTicked(const QString &id, bool ticked)
{
    // What's here already has nothing to tick.
    if (id.startsWith(QLatin1String("here:")) || m_present.contains(id))
        return;
    QStringList ids{id};
    if (id.startsWith(QLatin1String("tools:"))) {
        ids.clear();
        for (const RestoreSteps::Choice &choice : RestoreSteps::installChoices(m_steps.package()))
            if (choice.parent == id && !m_present.contains(choice.id))
                ids << choice.id;
    }
    // A Hyprland file ticks the user's own files it loads, which the new install has no copy of.
    if (ticked)
        for (const QJsonValue &value : m_steps.package().manifest.value("items").toArray())
            if (value.toObject().value("id").toString() == id)
                for (const QJsonValue &needed : value.toObject().value("needs").toArray())
                    ids << needed.toString();
    QStringList items = m_steps.items();
    for (const QString &each : std::as_const(ids)) {
        items.removeAll(each);
        if (ticked)
            items << each;
    }
    m_steps.setItems(items);
    emit changed();
}

void RestoreFlow::undo()
{
    if (m_steps.running() || m_undone.value("running").toBool())
        return;
    m_undone = {{"running", true}};
    emit changed();
    // Undo reads every restored file back to see it's unchanged, so it can take a while.
    QThread *thread = QThread::create([this] {
        QEventLoopLocker locker;
        const Restore::UndoResult result = m_steps.undoAll();
        QMetaObject::invokeMethod(this, [this, result] {
            m_undone = {{"putBack", result.putBack}, {"removed", result.removed}, {"kept", result.kept}};
            emit changed();
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void RestoreFlow::close()
{
    // Leaving is only offered before anything was written, or once it's all undone.
    if (m_steps.running() || m_unlocking)
        return;
    m_present.clear();
    m_presentStep = -1;
    if (!m_lockedIndex.isEmpty()) {
        m_lockedIndex.clear();
        m_active = false;
        m_passwordError.clear();
        emit changed();
        return;
    }
    if (m_steps.step() == RestoreSteps::Check)
        m_steps.undoAll();  // nothing to take back: this just ends the session
    m_active = false;
    m_openError.clear();
    emit changed();
}

void RestoreFlow::logOut()
{
    QProcess::startDetached(QStringLiteral("omarchy-system"), {QStringLiteral("logout")});
}

QString RestoreFlow::packageName() const
{
    return m_lockedIndex.isEmpty() ? m_steps.package().name : QFileInfo(m_lockedIndex).completeBaseName();
}

QVariantMap RestoreFlow::packageFacts() const
{
    const QJsonObject manifest = m_steps.package().manifest;
    qint64 size = 0;
    const QJsonArray parts = manifest.value("parts").toArray();
    for (const QJsonValue &part : parts)
        size += part.toObject().value("size").toInteger();
    return {{"hostname", manifest.value("hostname").toString()},
            {"created", QDateTime::fromString(manifest.value("created").toString(), Qt::ISODate).toLocalTime()},
            {"omarchyVersion", manifest.value("omarchyVersion").toString()},
            {"user", manifest.value("user").toString()},
            {"parts", int(parts.size())},
            {"size", size},
            {"encrypted", manifest.value("encrypted").toBool()}};
}

QVariantList RestoreFlow::outcomes() const
{
    QVariantList list;
    for (int step = RestoreSteps::Check; step <= RestoreSteps::Finish; ++step) {
        const RestoreSteps::Outcome o = m_steps.outcome(RestoreSteps::Step(step));
        QStringList skipped;
        int kept = 0;
        for (const Restore::Skip &skip : o.skipped) {
            skipped << skip.path + QStringLiteral(": ") + skip.reason;
            kept += skip.reason == Restore::keptReason();
        }
        QVariantList replacements;
        for (const RestoreSteps::Replacement &r : o.replacements)
            replacements << QVariantMap{{"instead", r.instead}, {"name", r.name}, {"version", r.version}, {"had", r.had}, {"outOfDate", r.outOfDate}};
        list << QVariantMap{{"replacements", replacements}, {"finished", o.finished}, {"ok", o.ok}, {"error", o.error}, {"notes", o.notes},
                            {"failed", o.failed}, {"missingIds", o.missingIds}, {"inUse", o.inUse}, {"skipped", skipped}, {"kept", kept}, {"written", o.written}};
    }
    return list;
}

// Each item's size and paths, read once from the package's list of files.
void RestoreFlow::loadMembers() const
{
    if (!m_sizes.isEmpty())
        return;
    for (const QJsonValue &value : m_steps.package().manifest.value("members").toArray()) {
        const QJsonObject member = value.toObject();
        m_sizes[member.value("item").toInt()] += member.value("size").toInteger();
        m_paths[member.value("item").toInt()] << member.value("path").toString();
    }
}

qint64 RestoreFlow::sizeOf(int item) const
{
    loadMembers();
    return m_sizes.value(item);
}

// A settings row's tip: what the catalogue says it is, then the files it writes.
QString RestoreFlow::aboutItem(int item, const QString &hint) const
{
    loadMembers();
    const QStringList paths = m_paths.value(item);
    if (paths.isEmpty())
        return hint;
    QString text = hint.isEmpty() ? QString() : hint + QStringLiteral("\n\n");
    text += tr("Writes:") + QStringLiteral("\n~/") + paths.mid(0, 8).join(QStringLiteral("\n~/"));
    if (paths.size() > 8)
        text += QLatin1Char('\n') + tr("and %Ln more", nullptr, int(paths.size() - 8));
    return text;
}

QVariantList RestoreFlow::checklist() const
{
    const PackageReader::Package package = m_steps.package();
    const QStringList ticked = m_steps.items();
    const int step = m_steps.step();
    QVariantList rows;
    // What this computer already has goes under one closed row at the end, nothing to tick.
    const QJsonArray items = package.manifest.value("items").toArray();
    // A plugin or theme from git that comes back with the user's changes says so, and its tip lists the files.
    const auto withChanges = [&](QVariantMap row, const QString &kind, const QString &name) {
        const QString changes = RestoreSteps::changesTo(package, kind, name);
        for (int i = 0; i < items.size() && !changes.isEmpty(); ++i)
            if (items[i].toObject().value("id").toString() == changes) {
                loadMembers();
                row["detail"] = tr("%1, %2").arg(row["detail"].toString(), tr("with your changes to %Ln files", nullptr, int(m_paths.value(i).size())));
                row["about"] = aboutItem(i, row["about"].toString());
            }
        return row;
    };
    const QString hereId = QStringLiteral("here:%1").arg(step);
    QVariantList here;
    for (const List &list : lists) {
        // Plugins run code in the shell, so each one is a row of its own, unticked until the user ticks it.
        if (list.step == step && QLatin1String(list.id) == QLatin1String("reinstall.plugins")) {
            for (const auto &[name, data] : package.report) {
                if (name != QLatin1String(list.file))
                    continue;
                for (const QJsonValue &value : QJsonDocument::fromJson(data).array()) {
                    const QJsonObject plugin = value.toObject();
                    if (plugin.value("kind").toString() != QLatin1String("git"))
                        continue;
                    const QString id = QStringLiteral("plugin:") + plugin.value("name").toString();
                    if (m_present.contains(id))
                        here << QVariantMap{{"id", id}, {"label", plugin.value("name").toString()}, {"detail", QString()}, {"hardware", false}, {"here", true}, {"parent", hereId}};
                    else
                        rows << withChanges({{"id", id}, {"label", plugin.value("name").toString()},
                                             {"detail", tr("plugin from %1").arg(plugin.value("url").toString())}, {"hardware", false},
                                             {"ticked", ticked.contains(id)}, {"about", plugin.value("description").toString()}},
                                            QStringLiteral("plugins"), plugin.value("name").toString());
                }
            }
            continue;
        }
    }
    // Each app, web app and git theme on its own row; command-line tools sit under one row per source,
    // which is ticked when all of them are and half-ticked when some are.
    const QList<RestoreSteps::Choice> choices = RestoreSteps::installChoices(package);
    for (const RestoreSteps::Choice &choice : choices) {
        if (choice.step != step)
            continue;
        if (m_present.contains(choice.id)) {
            here << QVariantMap{{"id", choice.id}, {"label", choice.label}, {"detail", QString()}, {"hardware", false}, {"here", true}, {"parent", hereId}};
            continue;
        }
        bool on = ticked.contains(choice.id), partial = false, group = choice.id.startsWith(QLatin1String("tools:"));
        if (group) {
            int all = 0, some = 0;
            for (const RestoreSteps::Choice &tool : choices)
                if (tool.parent == choice.id && !m_present.contains(tool.id)) {
                    ++all;
                    some += ticked.contains(tool.id);
                }
            if (all == 0)
                continue;  // every tool is here already
            on = some == all;
            partial = some > 0 && some < all;
        }
        const QVariantMap row{{"id", choice.id}, {"label", choice.label}, {"detail", choice.detail}, {"hardware", false},
                              {"ticked", on}, {"partial", partial}, {"parent", choice.parent}, {"group", group}, {"about", choice.about}};
        rows << (choice.id.startsWith(QLatin1String("theme:")) ? withChanges(row, QStringLiteral("themes"), choice.id.section(':', 1)) : row);
    }
    if (!here.isEmpty())
        rows << QVariantMap{{"id", hereId}, {"label", tr("Already on this computer")},
                            {"detail", tr("%Ln already here", nullptr, int(here.size()))},
                            {"group", true}, {"here", true}, {"hardware", false}}
             << here;
    for (int i = 0; i < items.size(); ++i) {
        const QJsonObject item = items[i].toObject();
        const QString id = item.value("id").toString();
        // The web apps' icons travel with the web apps' list, which already has a row.
        if (stepOf(item) != step || id == QLatin1String("reinstall.webapps"))
            continue;
        const QString app = item.value("app").toString(), label = QCoreApplication::translate("Omamove", item.value("label").toString().toUtf8().constData());
        // One of Omarchy's files says how much the user changed in it.
        QString detail = !app.isEmpty() ? label
            : id.startsWith(QLatin1String("handmade.plugins.")) ? tr("plugin made by hand")
            : id.startsWith(QLatin1String("handmade.themes.")) ? tr("theme made by hand") : QString();
        if (const int differs = item.value("differs").toInt(-1); differs >= 0) {
            QString hint = differs > 0 ? tr("%Ln lines changed", nullptr, differs) : tr("added by you");
            for (const QJsonValue &other : items)
                if (other.toObject().value("needs").toArray().contains(QJsonValue(id)))
                    hint = tr("%1, %2").arg(hint, tr("needed by %1").arg(other.toObject().value("label").toString()));
            detail = detail.isEmpty() ? hint : tr("%1, %2").arg(detail, hint);
        }
        rows << QVariantMap{{"id", id}, {"label", app.isEmpty() ? (label.isEmpty() ? id : label) : app},
                            {"detail", detail}, {"hardware", item.value("hardware").toBool()},
                            {"size", step == RestoreSteps::Personal ? sizeOf(i) : 0}, {"ticked", ticked.contains(id)},
                            {"about", step == RestoreSteps::Personal ? QString() : aboutItem(i, item.value("hint").toString())}};
    }
    return rows;
}

QVariantMap RestoreFlow::preview() const
{
    const Restore::Preview preview = m_steps.preview();
    const QString from = m_steps.package().manifest.value("home").toString();
    if (from.isEmpty() || (preview.rewritten.isEmpty() && preview.renamed.isEmpty() && preview.notRewritten.isEmpty()))
        return {};
    QStringList renamed;
    for (const auto &[before, after] : preview.renamed)
        renamed << before + QStringLiteral(" → ") + after;
    return {{"from", from}, {"rewritten", preview.rewritten}, {"renamed", renamed}, {"notRewritten", preview.notRewritten}};
}

QVariantMap RestoreFlow::changes() const
{
    if (m_steps.step() != RestoreSteps::Settings || m_changes.isEmpty())
        return {};
    Restore::Changes all;
    const QStringList ticked = m_steps.items();
    for (const QString &id : ticked) {
        const Restore::Changes these = m_changes.value(id);
        all.replaced += these.replaced;
        all.added += these.added;
        all.kept += these.kept;
    }
    for (QStringList *paths : {&all.replaced, &all.added, &all.kept}) {
        paths->sort();
        for (QString &path : *paths)
            path.prepend(QLatin1String("~/"));
    }
    // The theme is switched on with Omarchy's switches, so it comes and goes with their tick.
    const QString theme = ticked.contains(QLatin1String("omarchy.state")) ? m_steps.package().manifest.value("theme").toString() : QString();
    return {{"replaced", all.replaced}, {"added", all.added}, {"kept", all.kept}, {"theme", theme}};
}
