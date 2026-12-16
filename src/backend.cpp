#include "backend.h"

#include "age.h"
#include "diagnosticlog.h"
#include "filepicker.h"
#include "packagewriter.h"
#include "scanner.h"
#include "systemfacts.h"
#include "secret.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoopLocker>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QSysInfo>
#include <QUrl>

#include <cmath>

namespace {

// shortcut: what the whole pipeline managed on one 4-core machine (§11c), used as
// the ceiling when the drive is faster; measure the pipeline itself if estimates run off.
constexpr double PipelineSpeed = 100e6;

QString translated(const QString &text)
{
    return QCoreApplication::translate("Omamove", text.toUtf8().constData());
}

}

Backend::Backend(FilePicker *picker, const QString &home, const QString &omarchyPath, QObject *parent)
    : QObject(parent),
      m_picker(picker),
      m_home(home.isEmpty() ? QDir::homePath() : home),
      m_omarchyPath(!omarchyPath.isEmpty() ? omarchyPath
                                           : qEnvironmentVariable("OMARCHY_PATH", QStringLiteral("/usr/share/omarchy")))
{
    if (m_picker) {
        connect(m_picker, &FilePicker::folderSelected, this, [this](const QUrl &url) { setDestination(url.toLocalFile()); });
        connect(m_picker, &FilePicker::failed, this, &Backend::pickerFailed);
    }
    for (auto signal : {&PackModel::selectionChanged, &PackModel::encryptedChanged}) {
        connect(&m_model, signal, this, &Backend::packBlockerChanged);
        connect(&m_model, signal, this, &Backend::estimateChanged);
    }

    // Asked once, without holding up the window.
    auto *version = new QProcess(this);
    connect(version, &QProcess::finished, this, [this, version] {
        m_omarchyVersion = QString::fromUtf8(version->readAllStandardOutput()).trimmed().section('-', 0, 0);
        emit omarchyVersionChanged();
        version->deleteLater();
    });
    connect(version, &QProcess::errorOccurred, version, &QObject::deleteLater);
    version->start(QStringLiteral("omarchy-version"), {});
}

Backend::~Backend()
{
    *m_cancel = true;
    for (QThread *thread : std::as_const(m_threads))
        thread->wait();
}

QString Backend::userName() const
{
    return qEnvironmentVariable("USER", QDir(m_home).dirName());
}

QString Backend::destinationDrive() const
{
    if (m_destination.isEmpty())
        return {};
    const QStorageInfo storage(m_destination);
    const QString name = storage.name().isEmpty() ? storage.rootPath() : storage.name();
    return QStringLiteral("%1 (%2)").arg(name, QString::fromUtf8(storage.fileSystemType()));
}

qint64 Backend::freeBytes() const
{
    return m_destination.isEmpty() ? 0 : QStorageInfo(m_destination).bytesAvailable();
}

QString Backend::packageName() const
{
    QString host = QSysInfo::machineHostName();
    host.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]")), QStringLiteral("-"));
    return QStringLiteral("%1-%2").arg(host.isEmpty() ? QStringLiteral("omarchy") : host,
                                       QDate::currentDate().toString(Qt::ISODate));
}

bool Backend::unfinishedHere() const
{
    return !m_destination.isEmpty()
        && !PackageWriter::unfinished(QDir(m_destination).filePath(packageName()), packageName(), m_home).isEmpty();
}

double Backend::estimateSeconds() const
{
    const double speed = m_writeSpeed > 0 ? qMin(m_writeSpeed, PipelineSpeed) : 0;
    return speed > 0 ? double(m_model.selectedSize()) / speed : -1;
}

int Backend::partCount() const
{
    return qMax(1, int(std::ceil(double(m_model.selectedSize()) / double(partSize))));
}

QString Backend::packBlocker() const
{
    if (m_model.selectedCount() == 0)
        return tr("Tick at least one item to pack.");
    if (m_destination.isEmpty())
        return tr("Choose where to save the package.");
    if (!PackageWriter::hasRoomFor(m_destination, m_model.selectedSize()))
        return tr("There isn't enough free space there.");
    // An unfinished package carries on as it started, encrypted or not, with its own key.
    if (m_model.encrypted() && !unfinishedHere()) {
        if (m_password.isEmpty())
            return tr("Type a password for the package.");
        if (!Age::typeable(m_password))
            return tr("A password can't hold tabs, line breaks or other control characters.");
        if (m_password != m_passwordAgain)
            return tr("The two passwords don't match.");
        if (!m_passwordSaved)
            return tr("Tick “I've saved this password” to go on.");
        if (QStandardPaths::findExecutable(QStringLiteral("age")).isEmpty())
            return tr("Encrypted packages need age. Install it with omarchy-pkg-add age.");
    }
    return {};
}

void Backend::setPage(const QString &page)
{
    if (page == m_page)
        return;
    m_page = page;
    emit pageChanged();
}

void Backend::runWorker(const std::function<void()> &work)
{
    // The locker keeps the app running, windowless, until the work is done.
    QThread *thread = QThread::create([work] {
        QEventLoopLocker locker;
        work();
    });
    m_threads << thread;
    connect(thread, &QThread::finished, this, [this, thread] {
        m_threads.removeOne(thread);
        thread->deleteLater();
    });
    thread->start();
}

void Backend::scan()
{
    if (m_page == QLatin1String("scanning") || m_page == QLatin1String("packing"))
        return;
    setPage(QStringLiteral("scanning"));
    DiagnosticLog::info(QStringLiteral("Scanning %1").arg(m_home));
    runWorker([this, home = m_home, omarchyPath = m_omarchyPath] {
        const QJsonObject catalogue = Scanner::loadCatalogue();
        const QList<Scanner::Item> items = Scanner::scan(catalogue, home, omarchyPath + QStringLiteral("/config"));
        const SystemFacts::Lists lists = SystemFacts::collect(home);
        const QString noted = SystemFacts::notedReport(catalogue.value("notes").toArray());
        QMetaObject::invokeMethod(this, [this, items, catalogue, lists, noted, home] {
            m_model.setContents(items, catalogue, lists, noted, home);
            DiagnosticLog::info(QStringLiteral("Scan found %1 items").arg(m_model.itemCount()));
            setPage(QStringLiteral("choose"));
        }, Qt::QueuedConnection);
    });
}

void Backend::chooseDestination()
{
    if (m_picker)
        m_picker->chooseFolder();
}

void Backend::setDestination(const QString &folder)
{
    m_destination = folder;
    m_writeSpeed = 0;
    emit destinationChanged();
    emit estimateChanged();
    emit packBlockerChanged();
    if (folder.isEmpty())
        return;
    runWorker([this, folder] {
        const double speed = PackageWriter::measureWriteSpeed(folder);
        QMetaObject::invokeMethod(this, [this, folder, speed] {
            if (folder != m_destination)
                return;  // chosen again meanwhile
            m_writeSpeed = speed;
            emit estimateChanged();
        }, Qt::QueuedConnection);
    });
}

void Backend::discardUnfinished()
{
    PackageWriter::discard(QDir(m_destination).filePath(packageName()), packageName(), m_home);
    emit destinationChanged();
}

void Backend::pack()
{
    if (m_page != QLatin1String("choose") || !packBlocker().isEmpty())
        return;
    PackageWriter::Options options;
    options.home = m_home;
    options.folder = QDir(m_destination).filePath(packageName());
    options.name = packageName();
    options.partSize = partSize;
    if (m_model.encrypted() && !unfinishedHere())
        options.password = m_password;
    options.report = m_model.report();
    options.header = {{"appVersion", QCoreApplication::applicationVersion()},
                      {"omarchyVersion", m_omarchyVersion},
                      {"user", userName()},
                      {"home", m_home},
                      // The theme in use, switched on again when the settings are restored.
                      {"theme", [this] {
                           QFile name(m_home + QStringLiteral("/.local/state/omarchy/current/theme.name"));
                           return name.open(QIODevice::ReadOnly) ? QString::fromUtf8(name.readAll()).trimmed() : QString();
                       }()},
                      // The icon set in use, picked again with the theme; Omarchy's default when none was picked.
                      {"iconSet", [this] {
                           QFile name(m_home + QStringLiteral("/.local/state/omarchy/current/icons.name"));
                           const QString set = name.open(QIODevice::ReadOnly) ? QString::fromUtf8(name.readAll()).trimmed() : QString();
                           return set.isEmpty() ? QStringLiteral("papercraft") : set;
                       }()},
                      {"hostname", QSysInfo::machineHostName()},
                      {"created", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
    const QList<Scanner::Item> items = m_model.selectedItems();

    m_done = 0;
    m_total = m_model.selectedSize();
    m_working.clear();
    m_workingGroup.clear();
    m_stages = m_model.packingGroups();
    m_partsVerified = 0;
    m_skipped.clear();
    m_error.clear();
    m_packagePath = options.folder;
    m_packageSize = 0;
    *m_cancel = false;
    emit progressChanged();
    emit resultChanged();
    setPage(QStringLiteral("packing"));
    DiagnosticLog::info(QStringLiteral("Packing %1 items to %2").arg(items.size()).arg(options.folder));

    auto cancel = m_cancel;
    auto timer = std::make_shared<QElapsedTimer>();
    timer->start();
    options.progress = [this, cancel, timer](qint64 done, qint64 total) {
        if (timer->elapsed() >= 100 || done == total) {  // a few updates a second is plenty
            timer->restart();
            QMetaObject::invokeMethod(this, [this, done, total] {
                m_done = done;
                m_total = total;
                emit progressChanged();
            }, Qt::QueuedConnection);
        }
        return !*cancel;
    };
    options.working = [this](const QJsonObject &item) {
        const QString app = item.value("app").toString(), label = item.value("label").toString();
        const QString text = app.isEmpty() ? translated(label) : tr("%1: %2").arg(translated(app), translated(label));
        const QString group = item.value("group").toString();
        QMetaObject::invokeMethod(this, [this, text, group] {
            m_working = text;
            m_workingGroup = group;
            emit progressChanged();
        }, Qt::QueuedConnection);
    };
    options.verified = [this](int part) {
        QMetaObject::invokeMethod(this, [this, part] {
            m_partsVerified = part;
            emit progressChanged();
        }, Qt::QueuedConnection);
    };

    runWorker([this, items, options] {
        const PackageWriter::Result result = PackageWriter::pack(items, options);
        QMetaObject::invokeMethod(this, [this, result] {
            m_skipped = result.skipped + result.changed;
            m_error = result.error;
            if (result.status == PackageWriter::Result::Done) {
                m_done = m_total;
                for (const QFileInfo &file : QDir(m_packagePath).entryInfoList(QDir::Files))
                    m_packageSize += file.size();
                wipe(m_password);  // the package's key is locked with it; nothing needs it now
                wipe(m_passwordAgain);
                m_passwordSaved = false;
                emit packBlockerChanged();  // the fields empty too, so packing again asks for one
            }
            emit progressChanged();
            emit resultChanged();
            const QString page = result.status == PackageWriter::Result::Done ? QStringLiteral("packed")
                : result.status == PackageWriter::Result::Cancelled         ? QStringLiteral("stopped")
                                                                            : QStringLiteral("failed");
            DiagnosticLog::info(QStringLiteral("Packing ended: %1 %2").arg(page, result.error));
            setPage(page);
        }, Qt::QueuedConnection);
    });
}

void Backend::openPackageFolder()
{
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_packagePath));
}

void Backend::stop()
{
    *m_cancel = true;
}

void Backend::backToStart()
{
    // From the list back to the start; from a finished, stopped or failed pack back to the list.
    if (m_page == QLatin1String("start") || m_page == QLatin1String("scanning") || m_page == QLatin1String("packing"))
        return;
    setPage(m_page == QLatin1String("choose") ? QStringLiteral("start") : QStringLiteral("choose"));
}
