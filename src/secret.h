#pragma once

#include <QByteArray>
#include <QString>

#include <string.h>

// Qt shares a copied buffer until one copy changes, so filling a shared copy with zeros only
// zeros a fresh one. A holder that isn't the last lets go, and the last one wipes; explicit_bzero
// isn't dropped by the compiler the way a fill right before a clear can be.
inline void wipe(QByteArray &bytes)
{
    if (!bytes.isEmpty() && bytes.isDetached())
        explicit_bzero(bytes.data(), size_t(bytes.size()));
    bytes.clear();
}

inline void wipe(QString &text)
{
    if (!text.isEmpty() && text.isDetached())
        explicit_bzero(text.data(), size_t(text.size()) * sizeof(QChar));
    text.clear();
}
