#pragma once

#include <QByteArray>
#include <QString>

// Spots a token, key or password written into an ordinary settings file, so the file only
// travels encrypted. It says what it looks like and where, never the value itself.
namespace Tokens {

struct Found {
    int line = 0;  // 0 when there is none
    QString kind;  // English; translated where it is shown
};

// The first line of text that looks like it holds one. In a guide, where "password: …" is
// an example, only a token in a known format counts.
Found find(const QByteArray &text, bool guide = false);
// The same for a file: links, files that aren't text and ones over 1 MB, which no
// settings file is, hold none as far as this can tell.
Found findIn(const QString &path);

}
