// Moving to a home with another path (design §7.4): finding the old home in
// settings, rewriting it, and renaming folders whose names spell it out.
#pragma once

#include <QByteArray>
#include <QString>

namespace PathRewrite {

// Whether data names home as a path of its own: "/home/alex" or "/home/alex/x",
// never "/home/alex2".
bool mentions(const QByteArray &data, const QString &home);

// data with every such mention of from turned into to.
QByteArray rewrite(const QByteArray &data, const QString &from, const QString &to);

// path with each folder name that spells out from with dashes, as Claude Code's
// "-home-alex-Projects-x" does, spelling out to instead.
QString renamePath(const QString &path, const QString &from, const QString &to);

}
