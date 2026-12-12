#pragma once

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
};

struct WebApp {
    QString name;
    QString url;
    QString icon;
    QString iconFile;  // relative to home, when the icon is a file there
};

struct Lists {
    QStringList repo, aur, flatpak;
    QList<WebApp> webApps;
    QList<Source> plugins, themes;
};

// Every package Omarchy's own install lists name, so they aren't listed again.
QSet<QString> omarchyPackages(const QString &omarchyPath);
// One package per line, as pacman -Qq prints them, minus the given ones.
QStringList packagesBeyond(const QString &listing, const QSet<QString> &omarchy);
QList<Source> sources(const QString &home, const QString &folder);
QList<WebApp> webApps(const QString &home);
Lists collect(const QString &home, const QString &omarchyPath);

// Runs each catalogue note's command and writes what it said, as plain text.
QString notedReport(const QJsonArray &notes);

}
