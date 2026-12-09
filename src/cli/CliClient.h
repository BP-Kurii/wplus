#pragma once

#include <QString>
#include <QStringList>

namespace wplus::cli {

// The name the running w+ listens on (SingleInstance::defaultName of its data folder): the portable
// "data" folder next to the program or the user's data folder. Needs the application
// and organization names "wplus" (set by the callers).
QString instanceName();
// The headless w+ (started with --headless) listens on a name of its own.
QString headlessInstanceName();

// Runs a command line against the running w+, starting `program` first unless
// --no-start; prints the answer to standard output (errors to standard error) and returns the
// exit code (ExitCode).
int run(const QStringList &arguments, const QString &program);

// The command that the start of w+ hands to the running one or answers itself: --version and
// --help of the windowed program (Windows shows them in a message box).
QString versionText();

} // namespace wplus::cli
