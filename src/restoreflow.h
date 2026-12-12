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
    Q_PROPERTY(QString openError READ openError NOTIFY changed)
    Q_PROPERTY(int step READ step NOTIFY changed)
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(QString packageName READ packageName NOTIFY changed)
    Q_PROPERTY(QVariantMap packageFacts READ packageFacts NOTIFY changed)
    Q_PROPERTY(QVariantList outcomes READ outcomes NOTIFY changed)
    Q_PROPERTY(QVariantList checklist READ checklist NOTIFY changed)
    Q_PROPERTY(QVariantMap preview READ preview NOTIFY changed)
    Q_PROPERTY(QVariantMap undone READ undone NOTIFY changed)
    Q_PROPERTY(qint64 done READ done NOTIFY progressChanged)
    Q_PROPERTY(qint64 total READ total NOTIFY progressChanged)

public:
    // home and omarchyPath default to this user's and $OMARCHY_PATH; tests pass their own.
    explicit RestoreFlow(FilePicker *picker, const QString &home = {}, const QString &omarchyPath = {},
                         const QString &skel = {}, QObject *parent = nullptr);

    bool active() const { return m_active; }
    bool canResume() const;
    QString resumeName() const;
    QString openError() const { return m_openError; }
    int step() const { return m_steps.step(); }
    bool running() const { return m_steps.running(); }
    QString packageName() const { return m_steps.package().name; }
    QVariantMap packageFacts() const;
    QVariantList outcomes() const;
    QVariantList checklist() const;
    QVariantMap preview() const;
    QVariantMap undone() const { return m_undone; }
    qint64 done() const { return m_done; }
    qint64 total() const { return m_total; }

    Q_INVOKABLE void open();                       // asks for a package with the file picker
    Q_INVOKABLE void openPath(const QString &path);
    Q_INVOKABLE void resume();
    Q_INVOKABLE void run();
    Q_INVOKABLE void next();
    Q_INVOKABLE void skipSnapshot();
    Q_INVOKABLE void revertSettings();
    Q_INVOKABLE void setTicked(const QString &id, bool ticked);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void close();                      // leaves a restore that hasn't written anything
    Q_INVOKABLE void logOut();

signals:
    void changed();
    void progressChanged();

private:
    QStringList stepIds(int step) const;
    void runIfNothingToChoose();

    QPointer<FilePicker> m_picker;
    QString m_state;
    RestoreSteps m_steps;
    bool m_active = false;
    QString m_openError;
    QVariantMap m_undone;
    qint64 m_done = 0, m_total = 0;
};
