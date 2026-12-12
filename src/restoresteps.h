// The restore, one step at a time (design §5.2): each step runs, then waits for
// the user before the next. Where it is lives in a session file, so a restore
// carries on at the same step after the app closes or the machine restarts.
#pragma once

#include "packagereader.h"
#include "restore.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QStringList>

class QFileSystemWatcher;
class QThread;

class RestoreSteps : public QObject {
    Q_OBJECT
public:
    enum Step { Check, Snapshot, Apps, PluginsThemes, Settings, Personal, Secrets, Finish };
    Q_ENUM(Step)

    struct Config {
        QString home;
        QString state;        // the session, scripts and journals: ~/.local/state/omamove/restore
        QString omarchyPath;  // $OMARCHY_PATH
        QString skel = QStringLiteral("/etc/skel");
        QString cmdline = QStringLiteral("/proc/cmdline");  // tells Omarchy Sandbox apart
    };

    // How a step went, all of it translated.
    struct Outcome {
        bool finished = false;
        bool ok = false;
        QString error;        // why it stopped, when it did
        QStringList notes;    // worth knowing, not wrong: "made on a newer 4.x"
        QStringList failed;   // skipped and listed: packages not found, new config errors
        QList<Restore::Skip> skipped;  // files left as they were
        int written = 0;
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
    PackageReader::Package package() const { return m_package; }
    QStringList items() const { return m_items; }
    // The user's ticks for the steps still to run.
    void setItems(const QStringList &items);
    // What the move to another home changes, found by the Check step.
    Restore::Preview preview() const { return m_preview; }

    // Runs the current step; stepFinished follows.
    void run();
    // On to the next step, once the current one finished well.
    void next();
    // Past a snapshot that failed, after the user was warned app installs then can't be rolled back.
    void skipSnapshot();
    // Takes back the Settings step, when its settings made errors (listed in its outcome's failed).
    Restore::UndoResult revertSettings();
    // Takes back every file the restore wrote, newest step first, and ends the session.
    Restore::UndoResult undoAll();

signals:
    void stepFinished(RestoreSteps::Step step);
    void progress(qint64 done, qint64 total);

private:
    using Work = std::function<Outcome()>;
    void runWorker(const Work &work, const std::function<void(const Outcome &)> &then);
    void runInTerminal(const QString &script, const std::function<void(int code)> &then);
    void finishStep(const Outcome &outcome);
    void save() const;
    void watchState();
    bool openPackage(QString *error);
    Outcome restoreGroups(const QStringList &groups, const QString &journal);
    QString journal(const QString &name) const;

    Outcome check();
    QString appsScript(Outcome *outcome);
    Outcome appsResult();
    QString pluginsThemesScript(Outcome *outcome);
    Outcome pluginsThemesResult();
    Outcome settings();

    Config m_config;
    QString m_index;
    QByteArray m_identity;
    QStringList m_items;
    PackageReader::Package m_package;
    Step m_step = Check;
    bool m_running = false;
    QHash<int, Outcome> m_outcomes;
    Restore::Preview m_preview;
    QFileSystemWatcher *m_watcher = nullptr;
    QList<QThread *> m_threads;
};
