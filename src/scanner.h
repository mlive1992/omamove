#pragma once

#include <QJsonObject>
#include <QList>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>

// Finds what this home holds, sorted into the catalogue's items (design §6.1).
// Read-only: it never changes a file, and never follows a symlink.
namespace Scanner {

// A file that looks like it holds a token, key or password (Tokens::find).
struct Token {
    QString path;
    int line = 0;
    QString kind;
    qint64 size = 0;
};

struct Item {
    QString id;
    QString group;
    QString app;        // the app a sub-item belongs to ("Claude Code"), or empty
    QString label;
    QString hint;       // what the row holds, in plain words; its preview lists it
    QString travel;     // "copy" or "secret"
    bool hardware = false;
    bool rewrite = false;   // may hold the home path in text (§7.4)
    bool large = false;
    // A file of its own row (Omarchy & Hyprland): how many lines differ from Omarchy's
    // copy, or 0 for a file Omarchy doesn't ship; -1 for every other item.
    int differs = -1;
    QStringList needs;  // ids of the user's own files this one loads (hyprland.lua's require), to tick with it
    qint64 size = 0;
    int files = 0;
    QStringList paths;  // the files, relative to home, for catalogue items
    QString tree;       // or one whole subtree, for personal and Other items
    QStringList excluded;  // paths in the tree left out, each with everything below
    QList<Token> tokens;   // files of its own that only an encrypted package may hold
};

QJsonObject loadCatalogue(const QString &path = QStringLiteral(":/catalogue.json"));

// A catalogue pattern as a regular expression: * is any name part, ** any
// depth, and the match takes everything below a path.
QRegularExpression globRegex(const QString &glob);

// omarchyConfig is $OMARCHY_PATH/config, the defaults .config files are
// compared with; items that hold nothing are left out.
QList<Item> scan(const QJsonObject &catalogue, const QString &home, const QString &omarchyConfig);

// Every file of an item, as the scan counted it; a tree is walked again, so
// files that appeared since are included and ones that vanished are not.
void forEachFile(const QString &home, const Item &item, const std::function<void(const QString &)> &visit);

// Fills in the item's tokens, reading its files, except below a folder named in downloaded:
// program code an app fetched, which isn't the user's and breaks when a file is missing.
void findTokens(const QString &home, Item *item, const QSet<QString> &downloaded = {});

constexpr qint64 LargeSize = 1024LL * 1024 * 1024;

}
