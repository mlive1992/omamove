#pragma once

#include <QObject>
#include <QUrl>

// The file dialogs Omamove needs, behind an interface so tests can inject a
// fake. The real one is PortalFilePicker.
class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    virtual ~FilePicker() = default;

    // Pick an Omamove package (its first part) to restore from.
    virtual void openPackage() = 0;
    // Pick the folder a new package is written into: a USB stick, an external
    // disk, or another disk in this computer.
    virtual void chooseFolder() = 0;

signals:
    void openSelected(const QUrl &url);
    void folderSelected(const QUrl &url);
    void failed(const QString &message);
};
