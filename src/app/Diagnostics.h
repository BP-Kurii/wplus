#pragma once

#include <QString>

namespace wplus::diagnostics {

// A log for finding problems on the user's machine: WPLUS_DIAGNOSTICS=<file> writes
// timestamped lines there (milliseconds since the start of main). Off: nothing is done.
bool enabled();
void log(const QString &line);
// Milliseconds from the creation of the process until now (Windows; -1 elsewhere): shows
// time spent before main(), e.g. loading DLLs or a virus scanner checking them.
qint64 msSinceProcessCreation();

} // namespace wplus::diagnostics
