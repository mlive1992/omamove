#include "pathrewrite.h"

#include <QStringList>

namespace {

// A character that would make the match part of a longer name.
bool continuesName(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'
        || c == '.';
}

}

namespace PathRewrite {

// A home folder is an absolute path below /. An empty or bare "/" one, as a damaged or crafted
// package could claim, would match everywhere, or forever: nothing is rewritten for it.
static bool usable(const QString &home) { return home.size() > 1 && home.startsWith(QLatin1Char('/')); }

bool mentions(const QByteArray &data, const QString &home)
{
    if (!usable(home))
        return false;
    const QByteArray needle = home.toUtf8();
    for (qsizetype at = data.indexOf(needle); at >= 0; at = data.indexOf(needle, at + 1))
        if (at + needle.size() >= data.size() || !continuesName(data[at + needle.size()]))
            return true;
    return false;
}

QByteArray rewrite(const QByteArray &data, const QString &from, const QString &to)
{
    if (!usable(from))
        return data;
    const QByteArray needle = from.toUtf8(), replacement = to.toUtf8();
    QByteArray out;
    qsizetype last = 0;
    for (qsizetype at = data.indexOf(needle); at >= 0; at = data.indexOf(needle, at + needle.size())) {
        if (at + needle.size() < data.size() && continuesName(data[at + needle.size()]))
            continue;
        out += data.mid(last, at - last) + replacement;
        last = at + needle.size();
    }
    return last == 0 ? data : out + data.mid(last);
}

QString renamePath(const QString &path, const QString &from, const QString &to)
{
    if (!usable(from))
        return path;
    QString dashedFrom = from, dashedTo = to;
    dashedFrom.replace('/', '-');
    dashedTo.replace('/', '-');
    QStringList parts = path.split('/');
    for (QString &part : parts)
        if (part == dashedFrom || part.startsWith(dashedFrom + '-'))
            part = dashedTo + part.mid(dashedFrom.size());
    return parts.join('/');
}

}
