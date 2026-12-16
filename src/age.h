// Encryption with the age tool (design §7.1): each package gets its own key
// pair, its parts and index are encrypted to the public key, and the private
// key is kept in <name>.omamove.key, encrypted with the user's password.
#pragma once

#include <QByteArray>
#include <QProcess>
#include <QString>

#include <functional>

namespace Age {

// Whether a password can go through a terminal as typed: no line breaks or other control characters.
bool typeable(const QString &password);
bool available();

struct Key {
    QByteArray identity;  // the private key, as age-keygen writes it; wipe it after use
    QString recipient;    // the public key, age1…
};
Key generate(QString *error);

// Writes identity to path, encrypted with password.
bool lock(const QByteArray &identity, const QString &password, const QString &path, QString *error);
// Reads the identity back from path with password. A wrong password sets
// *wrongPassword, so the caller can ask again.
QByteArray unlock(const QString &path, const QString &password, QString *error, bool *wrongPassword = nullptr);

// Streams bytes through `age -r recipient`; what it writes goes to out.
class Encrypter {
public:
    using Out = std::function<bool(const QByteArray &bytes)>;
    Encrypter(const QString &recipient, Out out);
    ~Encrypter();  // stops age if it was left mid-way
    bool write(const char *data, qint64 size);
    bool finish();  // all of it written and age finished well

private:
    bool drain();
    QProcess m_process;
    Out m_out;
};

// Reads a file through `age -d` with identity.
class Decrypter {
public:
    Decrypter(const QString &path, const QByteArray &identity);
    ~Decrypter();
    // Bytes read, 0 at the end, or -1 when the file can't be decrypted whole.
    qint64 read(char *buffer, qint64 size);

private:
    QProcess m_process;
};

// Whether path is an age file: an encrypted package's index or part.
bool isEncrypted(const QString &path);

}
