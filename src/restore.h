// Writing a package's files into a home folder, and taking them out again
// (design §5.2, §5.3, §7.4, §8). Every write goes through a journal, so a
// restore can carry on after a crash and Undo knows what it changed.
#pragma once

#include "packagereader.h"

#include <QHash>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>

#include <functional>

namespace Restore {

struct Skip {
    QString path;    // inside the home folder
    QString reason;  // translated
};
// The reason for a file that was already here; every other reason means it was left out.
QString keptReason();

// What moving to another home path changes, shown before anything is written.
struct Preview {
    QStringList rewritten;                     // text files whose old home path is rewritten
    QList<QPair<QString, QString>> renamed;    // folders whose names spell out the old home
    QStringList notRewritten;                  // binary files that name the old home, left as they are
};
Preview preview(const PackageReader::Package &package, const QStringList &items, const QString &home);

// What restoring an item would do to the files in the home folder, by path.
struct Changes {
    QStringList replaced;  // Omarchy's own files that make way, kept for Undo
    QStringList added;
    QStringList kept;      // already here, and left as they are
};

struct Options {
    QString home;
    QString journal;        // folder for the journal and the replaced files, kept out of what's restored
    QString omarchyConfig;  // $OMARCHY_PATH/config: an existing file Omarchy ships may be replaced
    QString skel = QStringLiteral("/etc/skel");  // what a new user's home starts with, Omarchy's defaults too
    QStringList items;      // ids of the package's items to restore
    QStringList replace;    // folders, each ending in /, whose files may be replaced too: a plugin just cloned
    QString under;          // when set, only plain files below this folder, none executable: no links
    std::function<bool(qint64 done, qint64 total)> progress;  // returning false stops between files
    std::function<void(const QString &item)> itemDone;          // an item's last file is written, kept or skipped
};

struct Result {
    enum Status { Done, Cancelled, Failed };
    Status status = Failed;
    QString error;
    QList<Skip> skipped;
    int written = 0;
};

// Restores the items, or carries on with a restore that stopped: files the
// journal says are written are left alone, and one cut off mid-write is undone first.
Result restore(const PackageReader::Package &package, const Options &options);

// What restore() would do with each of options.items, by the item's id. Writes nothing.
QHash<QString, Changes> changes(const PackageReader::Package &package, const Options &options);

struct UndoResult {
    int putBack = 0;    // replaced files returned
    int removed = 0;    // added files taken away
    QStringList kept;   // changed since the restore, so left as they are
};

// Takes out what the restore journalled in journal wrote, and puts back what it
// replaced, except files changed since. Undoing again only retries those.
UndoResult undo(const QString &journal, const QString &home);

// Signs that home is already in use (§5.3), translated; empty on a fresh install.
// packagesBeyond lists packages installed beyond Omarchy's own. In Omarchy
// Sandbox, ~/Sandbox and the packages it sees from the computer running it
// aren't signs of use. Files under a path in ignore (Omamove itself, the package
// being opened) don't count either: both are expected on the new computer.
QStringList usedSigns(const QString &home, const QStringList &packagesBeyond, bool sandbox = false,
                      const QStringList &ignore = {});
// Whether this is an Omarchy Sandbox guest, which omarchy-sandbox marks with
// sbuser= on the kernel command line.
bool inSandbox(const QString &cmdline = QStringLiteral("/proc/cmdline"));

}
