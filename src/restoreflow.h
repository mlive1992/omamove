#pragma once

#include "restoresteps.h"

#include <QObject>
#include <QPointer>
#include <QVariantList>
#include <QVariantMap>

class FilePicker;

// The restore as the screens see it (sketch screens 4 to 6): the steps
// engine, the package it reads, and each step's checklist of what to bring.
class RestoreFlow : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool canResume READ canResume NOTIFY changed)
    Q_PROPERTY(QString resumeName READ resumeName NOTIFY changed)
    // The restore kept on this computer, for the start screen: {name, date, finished}; empty when there is none.
    Q_PROPERTY(QVariantMap lastRestore READ lastRestore NOTIFY changed)
    Q_PROPERTY(QString openError READ openError NOTIFY changed)
    Q_PROPERTY(int step READ step NOTIFY changed)
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(QString packageName READ packageName NOTIFY changed)
    Q_PROPERTY(QVariantMap packageFacts READ packageFacts NOTIFY changed)
    Q_PROPERTY(QVariantList outcomes READ outcomes NOTIFY changed)
    Q_PROPERTY(QVariantList checklist READ checklist NOTIFY changed)
    Q_PROPERTY(QStringList items READ items NOTIFY changed)
    Q_PROPERTY(QVariantMap preview READ preview NOTIFY changed)
    // What the Settings step would do with what's ticked: {replaced, added, kept, theme}; empty in every other step.
    Q_PROPERTY(QVariantMap changes READ changes NOTIFY changed)
    Q_PROPERTY(QVariantMap undone READ undone NOTIFY changed)
    // An encrypted package waiting for its password (sketch screen 4b).
    Q_PROPERTY(bool needsPassword READ needsPassword NOTIFY changed)
    Q_PROPERTY(bool unlocking READ unlocking NOTIFY changed)
    Q_PROPERTY(QString passwordError READ passwordError NOTIFY changed)
    // The user's password, for the steps that run Omarchy commands calling sudo.
    Q_PROPERTY(bool needsSudo READ needsSudo NOTIFY changed)
    Q_PROPERTY(bool sudoChecking READ sudoChecking NOTIFY changed)
    Q_PROPERTY(QString sudoError READ sudoError NOTIFY changed)
    // What the current step's commands print, for "Show details".
    Q_PROPERTY(QString log READ log NOTIFY logChanged)
    Q_PROPERTY(qint64 done READ done NOTIFY progressChanged)
    Q_PROPERTY(qint64 total READ total NOTIFY progressChanged)
    // The running step's items whose files are all dealt with, for its checklist.
    Q_PROPERTY(QStringList doneItems READ doneItems NOTIFY doneItemsChanged)

public:
    // home and omarchyPath default to this user's and $OMARCHY_PATH; tests pass their own.
    explicit RestoreFlow(FilePicker *picker, const QString &home = {}, const QString &omarchyPath = {},
                         const QString &skel = {}, QObject *parent = nullptr);

    bool active() const { return m_active; }
    bool canResume() const;
    QString resumeName() const;
    QVariantMap lastRestore() const;
    // Writes every step's outcome to a text file in the restore's state folder; returns its path.
    QString writeReport() const;
    QString openError() const { return m_openError; }
    int step() const { return m_steps.step(); }
    bool running() const { return m_steps.running(); }
    QString packageName() const;
    bool needsPassword() const { return !m_lockedIndex.isEmpty(); }
    bool unlocking() const { return m_unlocking; }
    QString passwordError() const { return m_passwordError; }
    QVariantMap packageFacts() const;
    QVariantList outcomes() const;
    QVariantList checklist() const;
    QVariantMap preview() const;
    QVariantMap changes() const;
    QVariantMap undone() const { return m_undone; }
    bool needsSudo() const { return !needsPassword() && m_steps.needsPassword(); }
    bool sudoChecking() const { return m_sudoChecking; }
    QString sudoError() const { return m_sudoError; }
    QString log() const { return m_steps.log(); }
    qint64 done() const { return m_done; }
    qint64 total() const { return m_total; }
    QStringList doneItems() const { return m_doneItems; }
    QStringList items() const { return m_steps.items(); }  // what is ticked

    Q_INVOKABLE void open();                       // asks for a package with the file picker
    Q_INVOKABLE void openPath(const QString &path);
    Q_INVOKABLE void resume();
    Q_INVOKABLE void unlock(const QString &password);
    Q_INVOKABLE void run();
    // Checks the password with sudo, then runs the step that needed it.
    Q_INVOKABLE void giveSudoPassword(const QString &password);
    Q_INVOKABLE void next();
    Q_INVOKABLE void passOver();                   // a step with nothing ticked
    Q_INVOKABLE void skipSnapshot();
    Q_INVOKABLE void restoreAnyway();
    Q_INVOKABLE void retryMissing();               // what the Apps or Plugins & themes step couldn't add
    Q_INVOKABLE void installInstead(const QString &instead, const QString &name);  // a replacement the user picked
    Q_INVOKABLE void revertSettings();
    Q_INVOKABLE void setTicked(const QString &id, bool ticked);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void close();                      // leaves a restore that hasn't written anything
    Q_INVOKABLE void logOut();
    Q_INVOKABLE void skipRest();
    Q_INVOKABLE void openReport();

signals:
    void changed();
    void progressChanged();
    void doneItemsChanged();
    void logChanged();

private:
    void begin(const QString &path, const QByteArray &identity);
    void runIfNothingToChoose();
    qint64 sizeOf(int item) const;
    QString aboutItem(int item, const QString &hint) const;
    void loadMembers() const;                 // what the package holds for its item, in bytes

    QPointer<FilePicker> m_picker;
    QString m_state;
    RestoreSteps m_steps;
    bool m_active = false;
    QString m_openError;
    QVariantMap m_undone;
    mutable QHash<int, qint64> m_sizes;            // by item, added up once for each package
    QHash<QString, Restore::Changes> m_changes;  // what the Settings step would do, by item
    mutable QHash<int, QStringList> m_paths;       // by item, the files it writes
    QString m_lockedIndex;  // waiting for its password
    bool m_resuming = false, m_unlocking = false;
    QString m_passwordError;
    bool m_sudoChecking = false;
    QString m_sudoError;
    qint64 m_done = 0, m_total = 0;
    QStringList m_doneItems;
    // What this computer already has, looked at once on reaching Apps and on reaching Plugins & themes.
    QSet<QString> m_present;
    QString m_home;
    int m_presentStep = -1;
};
