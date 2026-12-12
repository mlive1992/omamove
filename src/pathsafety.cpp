#include "pathsafety.h"

#include <QDir>
#include <QFileInfo>

namespace PathSafety {

bool isSafeRelative(const QString &path) {
    if (path.isEmpty() || path.startsWith('/') || path.contains('\\') || path.contains(QChar::Null))
        return false;
    const QStringList parts = path.split('/');
    for (const QString &part : parts)
        if (part.isEmpty() || part == "." || part == "..")
            return false;
    return true;
}

bool isBeneath(const QString &path, const QString &root) {
    const QString cleanPath = QDir::cleanPath(path);
    const QString cleanRoot = QDir::cleanPath(root);
    return cleanPath == cleanRoot || cleanPath.startsWith(cleanRoot + '/');
}

bool hasSymlink(const QString &root, const QString &relative, QString *reason) {
    if (!isSafeRelative(relative)) {
        if (reason)
            *reason = QStringLiteral("Unsafe relative path: %1").arg(relative);
        return true;
    }
    QString cursor = QDir::cleanPath(root);
    for (const QString &part : relative.split('/')) {
        cursor = QDir(cursor).filePath(part);
        if (QFileInfo(cursor).isSymLink()) {
            if (reason)
                *reason = QStringLiteral("Symbolic link in the path: %1").arg(relative);
            return true;
        }
    }
    return false;
}

QString relativeBelowHome(const QString &absolute, const QString &home) {
    const QString relative = QDir(home).relativeFilePath(absolute);
    if (relative == ".." || relative.startsWith("../") || QDir::isAbsolutePath(relative))
        return {};
    return QDir::cleanPath(relative);
}

bool createSafeParents(const QString &root, const QString &relativeDirectory, QString *error) {
    if (relativeDirectory.isEmpty() || relativeDirectory == ".")
        return true;
    if (!isSafeRelative(relativeDirectory)) {
        if (error)
            *error = QStringLiteral("Unsafe destination folder: %1").arg(relativeDirectory);
        return false;
    }
    QString cursor = QDir::cleanPath(root);
    for (const QString &part : relativeDirectory.split('/')) {
        cursor = QDir(cursor).filePath(part);
        const QFileInfo info(cursor);
        if (info.exists() || info.isSymLink()) {
            if (info.isSymLink() || !info.isDir()) {
                if (error)
                    *error = QStringLiteral("Not a normal folder: %1").arg(cursor);
                return false;
            }
        } else if (!QDir().mkdir(cursor)) {
            if (error)
                *error = QStringLiteral("Could not create folder: %1").arg(cursor);
            return false;
        }
    }
    return true;
}

} // namespace PathSafety
