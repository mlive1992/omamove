// Carried over from Omarchy Transfer v0.2. A private, size-capped log of what
// the app did (paths, counts, outcomes), never file contents or secrets.
#pragma once

#include <QString>

namespace DiagnosticLog {
void initialize();
void info(const QString &message);
void warning(const QString &message);
QString path();
}
