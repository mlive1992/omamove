#pragma once

#include "scanner.h"

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>

#include <functional>

// Writes a package (design §7.1): self-contained tar.zst parts of about 4 GB,
// files bigger than a part in pieces, every part read back and checked, an
// index holding the manifest written last, and a README for recovering the
// files by hand. It only ever reads the home it packs.
namespace PackageWriter {

constexpr int FormatVersion = 1;
// Under FAT32's 4 GiB file limit with room for compression's worst case.
constexpr qint64 DefaultPartSize = 4'000'000'000;

struct Options {
    QString home;
    QString folder;   // where the package goes
    QString name;     // file name stem: <name>.omamove, <name>.omamove.001, …
    qint64 partSize = DefaultPartSize;
    // Encrypts a new package with its own key, locked with this password
    // (§7.1). An unfinished encrypted package carries on without it.
    QString password;
    QJsonObject header;  // manifest fields the caller knows: versions, user, host, date
    QList<QPair<QString, QByteArray>> report;  // files stored under report/ in the index
    std::function<bool(qint64 done, qint64 total)> progress;  // returning false cancels
    std::function<void(const QJsonObject &item)> working;  // starting on an item's files: id, label, app, …
    std::function<void(int part)> verified;  // part n was written and read back
};

struct Result {
    enum Status { Done, Cancelled, Failed };
    Status status = Failed;
    QString error;
    QStringList skipped;  // couldn't be read, or vanished before their turn
    QStringList changed;  // kept changing while read, so not usable from the package
    int parts = 0;
};

// Packs the items, or carries on with an unfinished package of the same name,
// in which case the items it started with are packed and these are ignored.
Result pack(const QList<Scanner::Item> &items, const Options &options);

// The item ids an unfinished package in folder was packing, or empty.
QStringList unfinished(const QString &folder, const QString &name, const QString &home);
// Removes an unfinished package's parts and checkpoint, to start again.
void discard(const QString &folder, const QString &name, const QString &home);

bool hasRoomFor(const QString &folder, qint64 bytes);
// Bytes per second for a short synced write in folder, or 0 if it can't write there.
double measureWriteSpeed(const QString &folder);
QString readme(const QString &name, bool encrypted = false);

}
