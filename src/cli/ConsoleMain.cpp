// wplus.com (Windows): the command line of w+. Commands go to the running w+; anything
// else (files, start options) starts wplus.exe next to it with the same arguments.

#include "CliClient.h"
#include "CliSpec.h"

#include <QCoreApplication>
#include <QDir>
#include <QProcess>

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("wplus"));
    QCoreApplication::setApplicationName(QStringLiteral("wplus"));
    const QString program = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("wplus.exe"));
    const QStringList arguments = app.arguments().mid(1);
    if (wplus::cli::isCommandLine(arguments))
        return wplus::cli::run(arguments, program);
    // Files and start options: the windowed program does them (in the running w+ or a new one).
    return QProcess::startDetached(program, arguments, QDir::currentPath()) ? 0 : wplus::cli::ExitUnreachable;
}
