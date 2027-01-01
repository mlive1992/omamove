#pragma once

#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

// What travels as a list rather than as files (design §6.3), and what is
// only noted (§6.6). Read-only, like the scanner.
namespace SystemFacts {

// A plugin or theme folder and where it can come from again.
struct Source {
    QString name;
    QString kind;   // "git": reinstall from url; "package": a link into an installed package;
                    // "link": a link to a folder in home; "hand-made": pack the folder
    QString url;    // for "git"
    QString target; // for "package" and "link"
    // For "git": the files the user changed or added, inside the folder, and the version
    // of the plugin or theme they were changed on.
    QStringList changed = {};
    QString commit = {};
};

struct WebApp {
    QString name;
    QString url;
    QString icon;
    QString iconFile;  // relative to home, when the icon is a file there
};

struct PackageInfo {
    QString version, description, url;
};

struct Lists {
    QStringList repo, aur, flatpak;
    QHash<QString, QString> names;  // package or Flatpak id to its app launcher name; tools have none
    QHash<QString, PackageInfo> packages;  // what pacman says of each package
    // Packages held back on restore: kernels, firmware, microcode, drivers, fonts and libraries.
    QSet<QString> system;
    QList<WebApp> webApps;
    QList<Source> plugins, themes;
};

// Every package Omarchy's own install lists name, so they aren't listed again.
QSet<QString> omarchyPackages(const QString &omarchyPath);
// One package per line, as pacman -Qq prints them, minus the given ones.
QStringList packagesBeyond(const QString &listing, const QSet<QString> &omarchy);
QList<Source> sources(const QString &home, const QString &folder);
// Each package's version, description and website, from what pacman -Qi prints.
QHash<QString, PackageInfo> packageInfo(const QString &listing);
QList<WebApp> webApps(const QString &home);
// The launcher name of each package that has one, from its .desktop file in /usr/share/applications.
// Each package's app-launcher name, for those that have one; and, in system, the packages
// that are neither an app nor a command and hold only kernel, firmware, driver, font or library files.
QHash<QString, QString> launcherNames(const QStringList &packages, QSet<QString> *system = nullptr);
Lists collect(const QString &home);

// Runs each catalogue note's command and writes what it said, as plain text.
QString notedReport(const QJsonArray &notes);

}
