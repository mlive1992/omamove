// Opening a package written by PackageWriter: its index, its parts, and the
// files inside them (design §5.2 step 1, §7.1).
#pragma once

#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QString>

#include <functional>

namespace PackageReader {

struct Package {
    QString folder;  // where the index and its parts are
    QString name;    // the stem: <name>.omamove, <name>.omamove.001, …
    QJsonObject manifest;
    QList<QPair<QString, QByteArray>> report;  // report/ files: reinstall lists, notes
    QString error;   // why it can't be used; empty when it can
    bool encrypted = false;
    QByteArray identity;  // an encrypted package's unlocked key, in memory only
    bool ok() const { return error.isEmpty(); }
    bool locked() const { return encrypted && identity.isEmpty(); }
};

// Reads the index at path and checks every part it lists is beside it, whole.
// An encrypted package needs its unlocked key; without one it comes back locked.
Package open(const QString &path, const QByteArray &identity = {});
// Opens an encrypted package with its password, which unlocks <path>.key.
Package unlock(const QString &path, const QString &password, bool *wrongPassword = nullptr);

// Reads every part back and compares it with the checksum the index holds, or
// returns why not. progress returning false stops it, with an empty error.
QString verify(const Package &package, const std::function<bool(qint64 done, qint64 total)> &progress = {});

// Whether a package made on Omarchy `packed` restores onto `here` (§3): any 4.x
// from 4.6 on, with a warning when here is older than where it was made.
enum class VersionFit { Fits, OlderHere, Refused };
VersionFit versionFit(const QString &packed, const QString &here);

// Reads data of the member being visited into buffer, returning the bytes read,
// 0 at its end, or -1 on a damaged part.
using Read = std::function<qint64(char *buffer, qint64 size)>;

// Goes through the parts in order and calls visit for each member wanted says
// yes to, in the order they were written. Returns false, with *error set, when
// a part can't be read or visit returns false (with *error left as visit set it).
bool forEachMember(const Package &package, const std::function<bool(const QJsonObject &member)> &wanted,
                   const std::function<bool(const QJsonObject &member, const Read &read)> &visit, QString *error);

}
