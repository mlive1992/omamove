// The user's password for Omarchy's commands, asked once in the window.
// Omarchy's scripts call plain sudo; with no terminal, sudo runs the program in
// SUDO_ASKPASS for the password. That program is this app under another name,
// and it fetches the password from the window over a socket only this user can
// open. The password stays in memory: never on disk, in argv or in the environment.
#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

class QLocalServer;

namespace Askpass {

// The name sudo's helper runs under: main() answers instead of opening a window.
inline constexpr char helperName[] = "omamove-askpass";
// The environment variable that tells the helper where the socket is.
inline constexpr char socketVariable[] = "OMAMOVE_ASKPASS_SOCKET";

// The helper's side: prints the password the window holds, for sudo. Returns the exit code.
int answer();
// Asks the window's socket for the password; empty when it can't.
QByteArray fetch(const QString &socket);

// The window's side: holds the password and hands it to each helper that asks.
class Server : public QObject {
    Q_OBJECT
public:
    explicit Server(QObject *parent = nullptr);
    ~Server() override;

    bool holding() const { return !m_password.isEmpty(); }
    // Starts serving the password; false when the socket couldn't be made.
    bool hold(const QByteArray &password);
    // Forgets the password and closes the socket.
    void forget();
    QString socket() const;

private:
    QLocalServer *m_server = nullptr;
    QByteArray m_password;
};

}  // namespace Askpass
