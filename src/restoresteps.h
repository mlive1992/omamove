// The restore, one step at a time (design §5.2): each step runs, then waits for
// the user before the next. Where it is lives in a session file, so a restore
// carries on at the same step after the app closes or the machine restarts.
#pragma once

#include "askpass.h"
#include "packagereader.h"
#include "restore.h"

#include <QHash>

#include <atomic>
#include <QJsonObject>
#include <QElapsedTimer>
#include <QObject>
#include <QSet>
#include <QStringList>

class QFileSystemWatcher;
class QThread;

// The config errors `Hyprland --verify-config` reports, one per error, by its first line.
QSet<QString> hyprlandErrors(const QByteArray &text);

class RestoreSteps : public QObject {
    Q_OBJECT
public:
    enum Step { Check, Snapshot, Apps, PluginsThemes, Settings, Personal, Secrets, Finish };
    Q_ENUM(Step)

    // One thing the Apps or Plugins & themes step can install, ticked on its own.
    struct Choice {
        QString id;      // app:<package>, webapp:<name>, theme:<name>; a tools:<source> row holds tools
        QString label;   // the launcher name, or the package for a command-line tool
        QString detail;
        QString parent;  // the tools:<source> row a command-line tool sits under
        Step step;
        QString about = {};  // what the package says it is, for the row's tip
    };
    // Every choice the package offers, apps by their launcher names (§ apps.json); a package
    // made before those were recorded shows all its packages as command-line tools.
    static QList<Choice> installChoices(const PackageReader::Package &package);
    // Packages that are neither an app nor a command (libraries, fonts, drivers, the kernel): never installed, only listed.
    static QStringList systemPackages(const PackageReader::Package &package);
    // The id of the package's item with the user's changes to a git plugin or theme, empty when it
    // has none; kind is "plugins" or "themes".
    static QString changesTo(const PackageReader::Package &package, const QString &kind, const QString &name);
    // The apps, web apps, themes and plugins in the package that this computer already has.
    static QSet<QString> presentChoices(const PackageReader::Package &package, const QString &home);

    struct Config {
        QString home;
        QString state;        // the session, scripts and journals: ~/.local/state/omamove/restore
        QString omarchyPath;  // $OMARCHY_PATH
        QString skel = QStringLiteral("/etc/skel");
        QString cmdline = QStringLiteral("/proc/cmdline");  // tells Omarchy Sandbox apart
        QString helper = {};  // the program sudo runs for the password: this app, by default
    };

    // An AUR package that says it can stand in for one the AUR doesn't have by name.
    struct Replacement {
        QString instead;  // the package the old computer had
        QString name, version;
        QString had = {};        // the old computer's version, when this one is older than it
        bool outOfDate = false;  // marked so in the AUR
    };

    // How a step went, all of it translated.
    struct Outcome {
        bool finished = false;
        bool ok = false;
        QString error;        // why it stopped, when it did
        QStringList notes;    // worth knowing, not wrong: "made on a newer 4.x"
        QStringList failed;   // skipped and listed: packages not found, new config errors
        QStringList missingIds;  // the ticked rows (app:, webapp:, theme:, plugin:) that didn't arrive
        bool inUse = false;   // Check: this computer already has files of its own; the user may go on
        QList<Restore::Skip> skipped;  // files left as they were
        int written = 0;
        QList<Replacement> replacements = {};  // Apps: the user picks one, or none
    };

    explicit RestoreSteps(const Config &config, QObject *parent = nullptr);
    ~RestoreSteps() override;

    // A new restore of the package's items. Ids in items also opt in to the
    // reinstall lists: reinstall.repo, .aur, .flatpak, .webapps, .plugins, .themes.
    // identity is an encrypted package's unlocked key; it stays in memory only.
    bool start(const QString &index, const QStringList &items, QString *error, const QByteArray &identity = {});
    // Picks up the restore that was under way, at its step. False when there is none.
    bool resume(const QByteArray &identity = {});
    // The package of the restore that was under way, without picking it up.
    QString sessionIndex() const;

    Step step() const { return m_step; }
    bool running() const { return m_running; }
    Outcome outcome(Step step) const { return m_outcomes.value(step); }
    const PackageReader::Package &package() const { return m_package; }
    QStringList items() const { return m_items; }
    // The user's ticks for the steps still to run.
    void setItems(const QStringList &items);
    // What the move to another home changes, found by the Check step.
    Restore::Preview preview() const { return m_preview; }
    // What the Settings step would do to this computer's files, by item, ticked or not.
    QHash<QString, Restore::Changes> settingsChanges() const;

    // Whether the current step runs Omarchy commands that call sudo, and the
    // password for them isn't held yet. run() waits for it.
    bool needsPassword() const;
    // Checks the password with sudo and holds it in memory for the steps'
    // commands; then reports whether sudo took it.
    void givePassword(const QByteArray &password, const std::function<void(bool ok)> &then);
    // The output of the commands the current step runs, the last part of it.
    QString log() const;

    // Runs the current step; stepFinished follows.
    void run();
    // Stops the running step (not the check) and lets it end as done, with what
    // was finished kept and a note that the rest was skipped.
    void skipRest();
    // On to the next step, once the current one finished well.
    void next();
    // Past a snapshot that failed, after the user was warned app installs then can't be rolled back.
    void passOver();
    void skipSnapshot();
    // Goes on from a Check that found this computer in use, at the user's word.
    void restoreAnyway();
    // Opens Apps or Plugins & themes again when something didn't arrive: run() then tries only that.
    void reopen();
    // Opens Apps again to install one of its outcome's replacements: run() then installs only that.
    bool pickReplacement(const QString &instead, const QString &name);
    // Takes back the Settings step, when its settings made errors (listed in its outcome's failed).
    Restore::UndoResult revertSettings();
    // Takes back every file the restore wrote, newest step first, and ends the session.
    Restore::UndoResult undoAll();

signals:
    void stepFinished(RestoreSteps::Step step);
    void progress(qint64 done, qint64 total);
    void itemDone(const QString &item);
    void logChanged();

private:
    using Work = std::function<Outcome()>;
    void runWorker(const Work &work, const std::function<void(const Outcome &)> &then);
    void runInBackground(const QString &script, const std::function<void(int code)> &then);
    QString logFile() const;
    void finishStep(const Outcome &outcome);
    void save() const;
    void watchState();
    bool openPackage(QString *error);
    Outcome restoreGroups(const QStringList &groups, const QString &journal, const QString &under = {},
                          const QStringList &replace = {});
    QString journal(const QString &name) const;

    Outcome check();
    QString appsScript(Outcome *outcome);
    QString aurScript(const QSet<QString> &available, QStringList *script, Outcome *outcome);
    void missing(Outcome *o, const QString &failure, const QString &name, const QString &id) const;
    Outcome appsResult(const Outcome &before);
    QString pluginsThemesScript(Outcome *outcome);
    Outcome pluginsThemesResult();
    void switchOnPlugins(Outcome *o) const;
    void reportProgress(qint64 done, qint64 total);
    Outcome settings();

    Config m_config;
    QString m_index;
    QByteArray m_identity;
    QStringList m_items;
    QMap<QString, QString> m_picks;  // the AUR package the user picked, by the one it replaces
    QString m_only;                  // the pick to install on its own, for the next run
    PackageReader::Package m_package;
    Step m_step = Check;
    bool m_running = false;
    QHash<int, Outcome> m_outcomes;
    Restore::Preview m_preview;
    QFileSystemWatcher *m_watcher = nullptr;
    QList<QThread *> m_threads;
    std::atomic_bool m_skip = false;
    qint64 m_pid = 0;  // the running background script, a process group of its own
    Askpass::Server m_askpass;
    QElapsedTimer m_progressClock;  // worker thread only
};
