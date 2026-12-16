#pragma once

#include "packmodel.h"

#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QThread>

#include <atomic>
#include <memory>

class FilePicker;

// The pack flow (design §5.1): scan this computer, let the user choose, then
// write the package on a worker thread that outlives the window.
class Backend : public QObject {
    Q_OBJECT
    // "start", "scanning", "choose", "packing", "packed", "stopped" or "failed"
    Q_PROPERTY(QString page READ page NOTIFY pageChanged)
    Q_PROPERTY(PackModel *model READ model CONSTANT)
    Q_PROPERTY(QString omarchyVersion READ omarchyVersion NOTIFY omarchyVersionChanged)
    Q_PROPERTY(QString userName READ userName CONSTANT)

    Q_PROPERTY(QString destination READ destination NOTIFY destinationChanged)
    Q_PROPERTY(QString destinationDrive READ destinationDrive NOTIFY destinationChanged)
    Q_PROPERTY(qint64 freeBytes READ freeBytes NOTIFY destinationChanged)
    Q_PROPERTY(bool unfinishedHere READ unfinishedHere NOTIFY destinationChanged)
    Q_PROPERTY(double estimateSeconds READ estimateSeconds NOTIFY estimateChanged)
    Q_PROPERTY(int partCount READ partCount NOTIFY estimateChanged)

    Q_PROPERTY(QString password MEMBER m_password NOTIFY packBlockerChanged)
    Q_PROPERTY(QString passwordAgain MEMBER m_passwordAgain NOTIFY packBlockerChanged)
    Q_PROPERTY(bool passwordSaved MEMBER m_passwordSaved NOTIFY packBlockerChanged)
    Q_PROPERTY(QString packBlocker READ packBlocker NOTIFY packBlockerChanged)

    Q_PROPERTY(qint64 done READ done NOTIFY progressChanged)
    Q_PROPERTY(qint64 total READ total NOTIFY progressChanged)
    Q_PROPERTY(QString working READ working NOTIFY progressChanged)
    Q_PROPERTY(int partsVerified READ partsVerified NOTIFY progressChanged)
    // The packing stages (sketch screen 3): the groups being packed, and the one being written now.
    Q_PROPERTY(QVariantList stages READ stages NOTIFY resultChanged)
    Q_PROPERTY(QString workingGroup READ workingGroup NOTIFY progressChanged)
    Q_PROPERTY(QStringList skipped READ skipped NOTIFY resultChanged)
    Q_PROPERTY(QString error READ error NOTIFY resultChanged)
    Q_PROPERTY(QString packagePath READ packagePath NOTIFY resultChanged)
    Q_PROPERTY(qint64 packageSize READ packageSize NOTIFY resultChanged)  // on the drive, once packed

public:
    explicit Backend(FilePicker *picker, const QString &home = {}, const QString &omarchyPath = {},
                     QObject *parent = nullptr);
    ~Backend() override;

    QString page() const { return m_page; }
    PackModel *model() { return &m_model; }
    QString omarchyVersion() const { return m_omarchyVersion; }
    QString userName() const;
    QString destination() const { return m_destination; }
    QString destinationDrive() const;
    qint64 freeBytes() const;
    bool unfinishedHere() const;
    double estimateSeconds() const;
    int partCount() const;
    QString packBlocker() const;
    qint64 done() const { return m_done; }
    qint64 total() const { return m_total; }
    QString working() const { return m_working; }
    int partsVerified() const { return m_partsVerified; }
    QVariantList stages() const { return m_stages; }
    QString workingGroup() const { return m_workingGroup; }
    QStringList skipped() const { return m_skipped; }
    QString error() const { return m_error; }
    QString packagePath() const { return m_packagePath; }
    qint64 packageSize() const { return m_packageSize; }

    // The package's file name stem: this computer's name and today's date.
    QString packageName() const;
    qint64 partSize = 4'000'000'000;  // tests pack with smaller parts
    Q_PROPERTY(qint64 partSize MEMBER partSize CONSTANT)

    Q_INVOKABLE void scan();
    Q_INVOKABLE void chooseDestination();
    Q_INVOKABLE void setDestination(const QString &folder);
    Q_INVOKABLE void discardUnfinished();
    Q_INVOKABLE void pack();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void backToStart();
    Q_INVOKABLE void openPackageFolder();

signals:
    void pageChanged();
    void omarchyVersionChanged();
    void destinationChanged();
    void estimateChanged();
    void packBlockerChanged();
    void progressChanged();
    void resultChanged();
    void pickerFailed(const QString &message);

private:
    void setPage(const QString &page);
    void runWorker(const std::function<void()> &work);

    QPointer<FilePicker> m_picker;
    QString m_home, m_omarchyPath, m_omarchyVersion;
    PackModel m_model;
    QString m_page = QStringLiteral("start");
    QString m_destination;
    double m_writeSpeed = 0;
    QString m_password, m_passwordAgain;
    bool m_passwordSaved = false;
    qint64 m_done = 0, m_total = 0;
    QString m_working;
    QString m_workingGroup;
    QVariantList m_stages;
    int m_partsVerified = 0;
    QStringList m_skipped;
    QString m_error, m_packagePath;
    qint64 m_packageSize = 0;
    QList<QThread *> m_threads;
    std::shared_ptr<std::atomic<bool>> m_cancel = std::make_shared<std::atomic<bool>>(false);
};
