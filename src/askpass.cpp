#include "askpass.h"

#include <QCoreApplication>
#include <QFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QUuid>

#include <cstdio>
#include <sys/socket.h>
#include <unistd.h>

namespace Askpass {

// Only Omamove's own helper gets the password: the caller must be this user, running this very
// program (the helper is a link to it). The kernel vouches for the caller's user and process.
static bool trusted(const QLocalSocket *client)
{
    ucred caller{};
    socklen_t size = sizeof caller;
    if (getsockopt(int(client->socketDescriptor()), SOL_SOCKET, SO_PEERCRED, &caller, &size) != 0
        || caller.uid != getuid())
        return false;
    const QString self = QFile::symLinkTarget(QStringLiteral("/proc/self/exe"));
    return !self.isEmpty() && QFile::symLinkTarget(QStringLiteral("/proc/%1/exe").arg(caller.pid)) == self;
}

int answer()
{
    QByteArray password = fetch(qEnvironmentVariable(socketVariable));
    if (password.isEmpty())
        return 1;
    std::fwrite(password.constData(), 1, size_t(password.size()), stdout);
    password.fill('\0');
    return 0;
}

QByteArray fetch(const QString &path)
{
    if (path.isEmpty())
        return {};
    QLocalSocket socket;
    socket.connectToServer(path);
    if (!socket.waitForConnected(5000))
        return {};
    QByteArray password;
    while (!password.endsWith('\n') && socket.waitForReadyRead(5000))
        password += socket.readAll();
    if (!password.endsWith('\n')) {
        password.fill('\0');
        return {};
    }
    return password;
}

Server::Server(QObject *parent) : QObject(parent) {}

Server::~Server()
{
    forget();
}

bool Server::hold(const QByteArray &password)
{
    forget();
    m_server = new QLocalServer(this);
    // The socket sits in the user's own runtime folder, which no other user can
    // enter, under a name no one can guess, and is opened to the user only.
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    if (folder.isEmpty()
        || !m_server->listen(folder + QStringLiteral("/omamove-askpass-") + QUuid::createUuid().toString(QUuid::Id128))) {
        forget();
        return false;
    }
    m_password = password;
    connect(m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *client = m_server->nextPendingConnection()) {
            connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
            if (trusted(client))
                client->write(m_password + '\n');
            client->disconnectFromServer();
        }
    });
    return true;
}

void Server::forget()
{
    m_password.fill('\0');
    m_password.clear();
    delete m_server;
    m_server = nullptr;
}

QString Server::socket() const
{
    return m_server ? m_server->fullServerName() : QString();
}

}  // namespace Askpass
