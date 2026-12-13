#include "restoreflow.h"
#include <QJsonObject>
#include <QLocale>
#include <QSaveFile>
#include <QDesktopServices>

#include "age.h"
#include "filepicker.h"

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
    if (m_picker)
        connect(m_picker, &FilePicker::openSelected, this, [this](const QUrl &url) { openPath(url.toLocalFile()); });
    connect(&m_steps, &RestoreSteps::stepFinished, this, &RestoreFlow::changed);
    connect(&m_steps, &RestoreSteps::logChanged, this, &RestoreFlow::logChanged);
    connect(&m_steps, &RestoreSteps::progress, this, [this](qint64 done, qint64 total) {
        m_done = done;
        m_total = total;
        emit progressChanged();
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
    const QStringList titles{tr("Open and check"), tr("Safety snapshot"), tr("Apps"), tr("Plugins and themes"),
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
        QStringList kept;
        for (const Restore::Skip &skip : o.skipped)
            kept << skip.path + QStringLiteral(": ") + skip.reason;
        list(tr("Already here, so kept as they are:"), kept);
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
    QString error;
    if (!m_steps.start(path, {}, &error, identity)) {
        m_active = false;
        m_openError = error;
        emit changed();
        return;
    }
    // Everything the package holds starts ticked, except what was made for the
    // old computer's hardware, such as its monitors (§5.2).
    const PackageReader::Package package = m_steps.package();
    QStringList items;
    for (const QJsonValue &value : package.manifest.value("items").toArray()) {
        const QJsonObject item = value.toObject();
        if (!item.value("hardware").toBool())
            items << item.value("id").toString();
    }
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
                m_steps.resume(identity);
                m_undone.clear();
                emit changed();
                runIfNothingToChoose();
            } else {
                begin(index, identity);
            }
            identity.fill(0);
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void RestoreFlow::run()
{
    m_done = m_total = 0;
    emit progressChanged();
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
    bytes.fill('\0');
}

void RestoreFlow::next()
{
    m_steps.next();
    emit changed();
    runIfNothingToChoose();
}

void RestoreFlow::skipSnapshot()
{
    m_steps.skipSnapshot();
    emit changed();
    runIfNothingToChoose();
}

void RestoreFlow::runIfNothingToChoose()
{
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
    QStringList items = m_steps.items();
    items.removeAll(id);
    if (ticked)
        items << id;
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
        for (const Restore::Skip &skip : o.skipped)
            skipped << skip.path + QStringLiteral(": ") + skip.reason;
        list << QVariantMap{{"finished", o.finished}, {"ok", o.ok}, {"error", o.error}, {"notes", o.notes},
                            {"failed", o.failed}, {"skipped", skipped}, {"written", o.written}};
    }
    return list;
}

QVariantList RestoreFlow::checklist() const
{
    const PackageReader::Package package = m_steps.package();
    const QStringList ticked = m_steps.items();
    const int step = m_steps.step();
    QVariantList rows;
    for (const List &list : lists) {
        const int count = listCount(package, list.file);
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
                    rows << QVariantMap{{"id", id}, {"label", plugin.value("name").toString()},
                                        {"detail", plugin.value("url").toString()}, {"hardware", false},
                                        {"ticked", ticked.contains(id)}};
                }
            }
            continue;
        }
        if (list.step == step && count > 0)
            rows << QVariantMap{{"id", QLatin1String(list.id)}, {"label", QCoreApplication::translate("Omamove", list.label)},
                                {"detail", tr("(%Ln listed)", nullptr, count)}, {"hardware", false},
                                {"ticked", ticked.contains(QLatin1String(list.id))}};
    }
    for (const QJsonValue &value : package.manifest.value("items").toArray()) {
        const QJsonObject item = value.toObject();
        const QString id = item.value("id").toString();
        // The web apps' icons travel with the web apps' list, which already has a row.
        if (stepOf(item) != step || id == QLatin1String("reinstall.webapps"))
            continue;
        const QString app = item.value("app").toString(), label = QCoreApplication::translate("Omamove", item.value("label").toString().toUtf8().constData());
        rows << QVariantMap{{"id", id}, {"label", app.isEmpty() ? (label.isEmpty() ? id : label) : app},
                            {"detail", app.isEmpty() ? QString() : label}, {"hardware", item.value("hardware").toBool()},
                            {"ticked", ticked.contains(id)}};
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
