// Path checks carried over from Omarchy Transfer v0.2. Every path Omamove reads
// from a package or writes into a home folder goes through these, so a package
// can't reach outside the home it is restored into (design §8).
#pragma once

#include <QString>

// The reasons they give are English, for the diagnostic log; the window shows
// its own translated message.
namespace PathSafety {

// A non-empty relative path with no empty, ".", or ".." parts, no backslashes,
// and no NUL: the only shape a path inside a package may have.
bool isSafeRelative(const QString &path);

// Whether path is root itself or lies inside it, after cleaning both.
bool isBeneath(const QString &path, const QString &root);

// Whether any part of root/relative is a symbolic link (or relative is unsafe),
// with the reason in *reason.
bool hasSymlink(const QString &root, const QString &relative, QString *reason = nullptr);

// absolute as a path relative to home, or empty when it lies outside home.
QString relativeBelowHome(const QString &absolute, const QString &home);

// Creates root/relativeDirectory one part at a time, refusing any part that
// already exists as a symbolic link or a file, with the reason in *error.
bool createSafeParents(const QString &root, const QString &relativeDirectory, QString *error = nullptr);

} // namespace PathSafety
