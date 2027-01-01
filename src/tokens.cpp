#include "tokens.h"

#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QRegularExpression>

#include <algorithm>

namespace {

struct Format {
    const char *kind;
    bool digits;  // a real one has some; words that only start the same have none
    QRegularExpression pattern;
};

// Tokens that say what they are by how they start.
const QList<Format> &formats()
{
    static const QList<Format> all{
        {QT_TR_NOOP("private key"), false, QRegularExpression(QStringLiteral("-----BEGIN (?:[A-Z0-9]+ )*PRIVATE KEY(?: BLOCK)?-----"))},
        {QT_TR_NOOP("GitHub token"), true, QRegularExpression(QStringLiteral("\\b(?:gh[pousr]_[A-Za-z0-9]{36,}|github_pat_\\w{40,})"))},
        {QT_TR_NOOP("GitLab token"), true, QRegularExpression(QStringLiteral("\\bglpat-[\\w-]{20,}"))},
        {QT_TR_NOOP("Slack token"), true, QRegularExpression(QStringLiteral("\\bxox[a-z]-[\\w-]{10,}"))},
        {QT_TR_NOOP("AWS key"), true, QRegularExpression(QStringLiteral("\\b(?:AKIA|ASIA)[A-Z0-9]{16}\\b"))},
        {QT_TR_NOOP("API key"), true, QRegularExpression(QStringLiteral("\\b(?:sk-[\\w-]*[A-Za-z0-9]{16,}|AIza[\\w-]{35}|hf_[A-Za-z0-9]{30,}|npm_[A-Za-z0-9]{36}|tskey-[\\w-]{16,})"))},
        {QT_TR_NOOP("password in a web address"), false, QRegularExpression(QStringLiteral("\\b[a-z][a-z0-9+.-]*://[^\\s/:@\"'$<{]+:[^\\s/@\"'$<{]{3,}@"))},
    };
    return all;
}

// An example from a guide, or a stand-in to fill in, rather than someone's own.
bool madeUp(const QString &value)
{
    static const QRegularExpression words(QStringLiteral("example|placeholder|changeme|your[_-]|xxxx|\\*\\*\\*|\\.\\.\\."),
                                          QRegularExpression::CaseInsensitiveOption);
    return words.match(value).hasMatch() || std::all_of(value.begin(), value.end(), [&](QChar c) { return c == value.front(); });
}

bool hasDigit(const QString &value)
{
    return std::any_of(value.begin(), value.end(), [](QChar c) { return c.isDigit(); });
}

bool hasLetter(const QString &value)
{
    return std::any_of(value.begin(), value.end(), [](QChar c) { return c.isLetter(); });
}

// NAME=value, name: value or "name": "value", where the name says it is a secret. A value that
// only says where the secret is ($VAR, a path, a command, another setting) isn't one.
QString named(const QString &line)
{
    static const QRegularExpression token(
        QStringLiteral("(?:token|secret|api[_-]?key|access[_-]?key|private[_-]?key|secret[_-]?key)(?:[_-][a-z0-9]+)?"
                       "[\"']?\\s*[:=]\\s*[\"']?([A-Za-z0-9_+=.~-][A-Za-z0-9_+/=.~-]{11,})(?![\\w(\\[{$])"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression variable(QStringLiteral("\\A[A-Z][A-Z0-9]*(?:_[A-Z0-9]+)+\\z"));
    for (auto it = token.globalMatch(line); it.hasNext();) {
        const QString value = it.next().captured(1);
        if (hasDigit(value) && hasLetter(value) && !value.startsWith('~') && !value.startsWith(QLatin1String("./"))
            && !variable.match(value).hasMatch() && !madeUp(value))
            return QStringLiteral(QT_TR_NOOP("token or key"));
    }
    // A password is often plain words, so one counts when it's in quotes or given the shell's way.
    static const QRegularExpression password(
        QStringLiteral("(?:password|passwd|passphrase)(?:[\"']?\\s*[:=]\\s*([\"'])([^\"'\\s]{6,})\\1|=([^\\s\"'#;,)]{6,}))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression elsewhere(QStringLiteral("\\A(?:[$%<{(`~/]|\\.\\.?/|[a-z]+:)|[({]|\\A(?:prompt|string|required|optional|password)\\z"),
                                              QRegularExpression::CaseInsensitiveOption);
    for (auto it = password.globalMatch(line); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        const QString value = match.captured(2) + match.captured(3);
        if (!elsewhere.match(value).hasMatch() && !madeUp(value))
            return QStringLiteral(QT_TR_NOOP("password"));
    }
    return {};
}

}

namespace Tokens {

Found find(const QByteArray &text, bool guide)
{
    // Every check needs one of these somewhere, and most files have none, so the rest is rarely run.
    static const QRegularExpression any(
        QStringLiteral("PRIVATE KEY|gh[pousr]_|github_pat_|glpat-|xox[a-z]-|AKIA|ASIA|sk-|AIza|hf_|npm_|tskey-|://[^\\s/]*@"
                       "|(?i:token|secret|api[_-]?key|access[_-]?key|private[_-]?key|passw|passphrase)"));
    const QString all = QString::fromUtf8(text);
    if (!any.match(all).hasMatch())
        return {};
    int number = 0;
    for (const QStringView view : QStringTokenizer(all, u'\n')) {
        ++number;
        if (!any.matchView(view).hasMatch())
            continue;
        const QString line = view.toString();
        for (const Format &format : formats())
            if (const QRegularExpressionMatch match = format.pattern.match(line);
                match.hasMatch() && !madeUp(match.captured()) && (!format.digits || hasDigit(match.captured())))
                return {number, QLatin1String(format.kind)};
        if (const QString kind = guide ? QString() : named(line); !kind.isEmpty())
            return {number, kind};
    }
    return {};
}

Found findIn(const QString &path)
{
    QFile file(path);
    if (QFileInfo(path).isSymLink() || file.size() > (1 << 20) || !file.open(QIODevice::ReadOnly))
        return {};
    const QByteArray head = file.read(8192);
    return head.contains('\0') ? Found() : find(head + file.readAll(), path.endsWith(QLatin1String(".md")));
}

}
