#include "age.h"

#include "secret.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QFile>
#include <QStandardPaths>

#include <algorithm>

#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {

const auto tr = [](const char *text) { return QCoreApplication::translate("Age", text); };

const QString program = QStringLiteral("age");

struct TtyResult {
    bool ok = false;
    QByteArray output;
    QByteArray errors;
};

// age reads a password only from a terminal, so it runs with a
// pseudo-terminal as its controlling terminal, and each prompt there is
// answered with the password. Input and output go through ordinary pipes,
// and the password never reaches a command line or the environment.
TtyResult runWithPassword(const QStringList &arguments, const QByteArray &input, const QString &password)
{
    TtyResult result;
    // The terminal reads a line, so a line break ends the password early and other control
    // characters erase, or stop age: such a password couldn't be typed back in either.
    if (!Age::typeable(password)) {
        result.errors = "the password holds a control character";
        return result;
    }
    int master = -1, slave = -1;
    if (::openpty(&master, &slave, nullptr, nullptr, nullptr) != 0)
        return result;
    ::fcntl(master, F_SETFD, FD_CLOEXEC);
    QProcess process;
    process.setChildProcessModifier([slave] {
        ::setsid();
        ::ioctl(slave, TIOCSCTTY, 0);
    });
    process.start(program, arguments);
    const bool started = process.waitForStarted();
    ::close(slave);
    if (!started) {
        ::close(master);
        return result;
    }
    process.write(input);
    process.closeWriteChannel();

    QByteArray answer = password.toUtf8() + '\n', seen;
    int answered = 0;
    QDeadlineTimer deadline(120000);  // scrypt takes about a second; something is wrong long before this
    while (process.state() != QProcess::NotRunning && !deadline.hasExpired()) {
        pollfd fd{master, POLLIN, 0};
        if (::poll(&fd, 1, 20) > 0) {
            char buffer[512];
            const ssize_t n = ::read(master, buffer, sizeof buffer);
            if (n > 0)
                seen.append(buffer, n);
        }
        // "Enter passphrase", then "Confirm passphrase" when encrypting.
        while (seen.count("passphrase") > answered) {
            if (::write(master, answer.constData(), size_t(answer.size())) != answer.size())
                break;
            ++answered;
        }
        process.waitForFinished(20);
    }
    wipe(answer);
    ::close(master);
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished();
    }
    result.output = process.readAllStandardOutput();
    result.errors = process.readAllStandardError();
    result.ok = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    return result;
}

}

namespace Age {

bool typeable(const QString &password)
{
    return std::none_of(password.cbegin(), password.cend(), [](QChar c) { return c.category() == QChar::Other_Control; });
}

bool available()
{
    return !QStandardPaths::findExecutable(program).isEmpty();
}

Key generate(QString *error)
{
    QProcess process;
    process.start(QStringLiteral("age-keygen"), {});
    process.waitForFinished();
    Key key;
    key.identity = process.readAllStandardOutput();
    for (const QByteArray &line : key.identity.split('\n'))
        if (line.startsWith("# public key: "))
            key.recipient = QString::fromLatin1(line.mid(14).trimmed());
    if (process.exitCode() != 0 || key.recipient.isEmpty() || !key.identity.contains("AGE-SECRET-KEY-")) {
        wipe(key.identity);
        key = {};
        *error = tr("age couldn't make a key for the package.");
    }
    return key;
}

bool lock(const QByteArray &identity, const QString &password, const QString &path, QString *error)
{
    const TtyResult result = runWithPassword({QStringLiteral("--passphrase"), QStringLiteral("--output"), path}, identity, password);
    if (!result.ok || !isEncrypted(path)) {
        QFile::remove(path);
        *error = tr("age couldn't lock the package's key: %1").arg(QString::fromUtf8(result.errors).trimmed());
        return false;
    }
    return true;
}

QByteArray unlock(const QString &path, const QString &password, QString *error, bool *wrongPassword)
{
    if (wrongPassword)
        *wrongPassword = false;
    if (!QFile::exists(path)) {
        *error = tr("The package's key file is missing. Put %1 back in the folder with the package.").arg(path.section('/', -1));
        return {};
    }
    TtyResult result = runWithPassword({QStringLiteral("--decrypt"), QStringLiteral("--"), path}, {}, password);
    if (result.ok && result.output.contains("AGE-SECRET-KEY-"))
        return result.output;
    wipe(result.output);
    if (result.errors.contains("incorrect passphrase")) {
        if (wrongPassword)
            *wrongPassword = true;
        *error = tr("That password didn't open the package. Check it and try again; there's no limit on tries.");
    } else {
        *error = tr("age couldn't open the package's key: %1").arg(QString::fromUtf8(result.errors).trimmed());
    }
    return {};
}

Encrypter::Encrypter(const QString &recipient, Out out) : m_out(std::move(out))
{
    m_process.start(program, {QStringLiteral("--recipient"), recipient});
    m_process.waitForStarted();
}

// A pack that stops, or a read that ends early, leaves age waiting on a pipe.
void stop(QProcess &process)
{
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished();
    }
}

Encrypter::~Encrypter()
{
    stop(m_process);
}

Decrypter::~Decrypter()
{
    stop(m_process);
}

bool Encrypter::drain()
{
    const QByteArray bytes = m_process.readAllStandardOutput();
    return bytes.isEmpty() || m_out(bytes);
}

bool Encrypter::write(const char *data, qint64 size)
{
    if (m_process.state() != QProcess::Running || m_process.write(data, size) != size)
        return false;
    // Waiting to write also reads what age has written, so neither pipe fills up.
    while (m_process.bytesToWrite() > (4 << 20))
        if (!m_process.waitForBytesWritten(-1) || !drain())
            return false;
    return drain();
}

bool Encrypter::finish()
{
    m_process.closeWriteChannel();
    while (!m_process.waitForFinished(100))
        if (m_process.state() == QProcess::NotRunning || !drain())
            return false;
    return drain() && m_process.exitStatus() == QProcess::NormalExit && m_process.exitCode() == 0;
}

Decrypter::Decrypter(const QString &path, const QByteArray &identity)
{
    // The identity goes in on standard input, never into a file.
    m_process.start(program, {QStringLiteral("--decrypt"), QStringLiteral("--identity"), QStringLiteral("-"), QStringLiteral("--"), path});
    m_process.waitForStarted();
    m_process.write(identity);
    m_process.closeWriteChannel();
}

qint64 Decrypter::read(char *buffer, qint64 size)
{
    while (m_process.bytesAvailable() == 0) {
        if (m_process.state() == QProcess::NotRunning)
            // age checks every chunk, and fails on any change or a cut-off end.
            return m_process.error() != QProcess::FailedToStart && m_process.exitStatus() == QProcess::NormalExit
                       && m_process.exitCode() == 0 ? 0 : -1;
        m_process.waitForReadyRead(100);
    }
    return m_process.read(buffer, size);
}

bool isEncrypted(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && file.read(21) == "age-encryption.org/v1";
}

}
