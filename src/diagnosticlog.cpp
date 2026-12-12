#include "diagnosticlog.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QStandardPaths>
#include <QTextStream>

namespace {
QMutex logMutex;
QString logFilePath;
constexpr qint64 kMaxLogBytes = 4 * 1024 * 1024;

void appendLine(const QString &level, const QString &message) {
    QMutexLocker locker(&logMutex);
    if (logFilePath.isEmpty())
        return;
    if (QFileInfo(logFilePath).isSymLink())
        return;

    QFile file(logFilePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        return;
    const QString line = QStringLiteral("%1 [%2] %3\n")
                             .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs), level, message);
    file.write(line.toUtf8());
    file.flush();
    file.close();
    QFile::setPermissions(logFilePath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
}
}

namespace DiagnosticLog {
void initialize() {
    QMutexLocker locker(&logMutex);
    if (!logFilePath.isEmpty())
        return;
    const QString dataRoot = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (dataRoot.isEmpty())
        return;
    if (QFileInfo(dataRoot).isSymLink())
        return;
    const QString logsDirectory = QDir(dataRoot).filePath(QStringLiteral("logs"));
    if (QFileInfo(logsDirectory).isSymLink())
        return;
    if (!QDir().mkpath(logsDirectory))
        return;
    QFile::setPermissions(dataRoot, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    QFile::setPermissions(logsDirectory, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    logFilePath = QDir(logsDirectory).filePath(QStringLiteral("omamove.log"));
    if (QFileInfo(logFilePath).isSymLink()) {
        logFilePath.clear();
        return;
    }

    const QFileInfo existing(logFilePath);
    if (existing.exists() && existing.size() > kMaxLogBytes) {
        const QString previousPath = logFilePath + QStringLiteral(".1");
        if (QFileInfo::exists(previousPath))
            QFile::remove(previousPath);
        QFile::rename(logFilePath, previousPath);
        QFile::setPermissions(previousPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }
}

void info(const QString &message) { appendLine(QStringLiteral("INFO"), message); }
void warning(const QString &message) { appendLine(QStringLiteral("WARN"), message); }
QString path() {
    QMutexLocker locker(&logMutex);
    return logFilePath;
}
}
