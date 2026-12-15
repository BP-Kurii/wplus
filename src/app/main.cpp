#include "AppSettings.h"
#include "Diagnostics.h"
#include "FileAssociations.h"
#include "MainWindow.h"
#include "SettingsProfiles.h"
#include "RemoteControl.h"
#include "RemoteFiles.h"
#include "cli/CliClient.h"
#include "cli/CliSpec.h"
#include "cli/SingleInstance.h"
#include "ThemedIcons.h"
#include "Translations.h"
#include "wplus_version.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QMessageBox>
#include <QSettings>
#include <QTimer>

#include <cstdio>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

int main(int argc, char *argv[])
{
#ifdef Q_OS_WIN
    // DLLs are never looked for in the current folder: opened by a double-click, that is the
    // folder of the file (Downloads), and a DLL put there could be loaded with w+'s rights.
    // PluginManager keeps it so (it sets "" again after a plugin's own folder).
    SetDllDirectoryW(L"");
    SetSearchPathMode(BASE_SEARCH_PATH_ENABLE_SAFE_SEARCHMODE | BASE_SEARCH_PATH_PERMANENT);
#endif
    // Started by ssh as SSH_ASKPASS for an SFTP transfer: ask the running w+, print the answer.
    if (int code = 0; wplus::RemoteFiles::runAskpass(argc, argv, &code))
        return code;
    // WPLUS_STARTUP_TIMING=1: prints how long each step of the start takes and quits once
    // the window is up (to measure the start against the 0.5 s goal).
    // WPLUS_DIAGNOSTICS=<file>: the same steps and more go into a log (see Diagnostics.h).
    QElapsedTimer clock;
    clock.start();
    const bool timing = qEnvironmentVariableIsSet("WPLUS_STARTUP_TIMING");
    const auto mark = [&](const char *step) {
        if (timing)
            std::fprintf(stderr, "%6lld ms  %s\n", static_cast<long long>(clock.elapsed()), step);
        wplus::diagnostics::log(QString::fromLatin1(step));
    };
    if (wplus::diagnostics::enabled())
        wplus::diagnostics::log(QStringLiteral("start of main, %1 ms after the process was created")
                                    .arg(wplus::diagnostics::msSinceProcessCreation()));

    // The command line: "wplus doc read ..." talks to the running w+ and ends, without
    // a window or QtWidgets (on Windows wplus.com does it for consoles; this works for scripts).
    {
        QStringList raw;
        for (int i = 1; i < argc; ++i)
            raw << QString::fromLocal8Bit(argv[i]);
#ifdef Q_OS_WIN
        const bool console = wplus::cli::isCommandLine(raw) && !raw.contains(QStringLiteral("--version")) && !raw.contains(QStringLiteral("-v"))
                             && !raw.contains(QStringLiteral("--help")) && !raw.contains(QStringLiteral("-h"));
#else
        const bool console = wplus::cli::isCommandLine(raw);
#endif
        if (console) {
            QCoreApplication cli(argc, argv);
            QCoreApplication::setOrganizationName(QStringLiteral("wplus"));
            QCoreApplication::setApplicationName(QStringLiteral("wplus"));
            return wplus::cli::run(cli.arguments().mid(1), QCoreApplication::applicationFilePath());
        }
    }

    QApplication app(argc, argv);
#ifdef Q_OS_WIN
    // The helper w+ starts with administrator rights to register for all users.
    if (app.arguments().contains(QStringLiteral("--file-associations")))
        return wplus::FileAssociations::runFromCommandLine(app.arguments());
#endif
    QCoreApplication::setOrganizationName(QStringLiteral("wplus"));
    QCoreApplication::setApplicationName(QStringLiteral("wplus"));
    QCoreApplication::setApplicationVersion(QStringLiteral(WPLUS_VERSION));
    QApplication::setWindowIcon(wplus::applicationIcon()); // every window and dialog
#ifdef Q_OS_WIN
    // A windowed program has no console: --version and --help in a message box (wplus.com prints them).
    if (wplus::cli::isCommandLine(app.arguments().mid(1))) {
        const QString first = app.arguments().value(1);
        const bool version = first == QLatin1String("-v") || first == QLatin1String("--version");
        QMessageBox::information(nullptr, QStringLiteral("w+"), version ? wplus::cli::versionText() : wplus::cli::helpText());
        return 0;
    }
#endif
    QGuiApplication::setDesktopFileName(QStringLiteral("wplus")); // Wayland: the icon of wplus.desktop
    mark("application");

    // Portable mode: a folder "data" next to the program holds settings and data.
    const QString portable = wplus::AppSettings::portableSettingsFile();
    wplus::AppSettings settings(portable.isEmpty() ? nullptr
                                                   : std::make_unique<QSettings>(portable, QSettings::IniFormat));
    const QString instanceName = wplus::SingleInstance::defaultName(settings.dataDirectory());
    // One w+ per user: hand the files to the running one and quit. --new-window
    // starts another one anyway; start-up measurements always run their own.
    QStringList files = app.arguments().mid(1);
    const bool newWindow = files.removeAll(QStringLiteral("--new-window")) > 0;
    const bool readOnly = files.removeAll(QStringLiteral("--readonly")) > 0;
    // The headless w+ of the command line: no window, no session, a channel of its own.
    const bool headless = files.removeAll(QStringLiteral("--headless")) > 0;
    if (files.removeAll(QStringLiteral("--offline")) > 0)
        settings.setOfflineForSession();
    const bool single = settings.values().singleInstance && !newWindow && !timing && !headless;
    // Listens at once when this start is the one, so starts at the same moment (several files
    // opened together) find it instead of opening windows of their own.
    wplus::SingleInstance instance(headless ? instanceName + QStringLiteral("-headless") : instanceName);
    if (headless && !instance.listen())
        return 0; // one headless w+ is enough
    if (single && instance.claim(files, QDir::currentPath(), 10000, readOnly) == wplus::SingleInstance::Role::HandedOver)
        return 0;
    // Without "one w+" the first window still takes the command line's commands.
    bool owner = single; // this w+ takes the commands (and so their temporary settings)
    if (!single && !timing && !headless)
        owner = instance.listen();
    // Temporary settings of a run that ended without undoing them (a crash): undone now.
    if (owner)
        wplus::SettingsProfiles(&settings).endTemporary(true);
    mark("single instance check");
    wplus::setUserTranslationFolder(settings.dataDirectory() + QStringLiteral("/translations"));
    wplus::installTranslations(settings.values().language);
    mark("settings and translations");
    wplus::MainWindow::setLoadPluginsInBackground(true); // no wait for virus scanners
    wplus::MainWindow window(&settings);
    window.setHeadless(headless);
    mark("main window");
    QObject::connect(&instance, &wplus::SingleInstance::filesReceived, &window, &wplus::MainWindow::openFromOtherStart);
    // The headless w+ ends 15 minutes after its last command.
    QTimer idleEnd;
    idleEnd.setSingleShot(true);
    idleEnd.setInterval(15 * 60 * 1000);
    QObject::connect(&idleEnd, &QTimer::timeout, &app, &QCoreApplication::quit);
    instance.setCommandHandler([&window, &idleEnd, headless](const QJsonObject &request, const wplus::SingleInstance::Reply &reply,
                                                             const wplus::SingleInstance::Alive &alive) {
        if (headless)
            idleEnd.start();
        window.remoteControl()->handle(request, reply, alive);
    });
    if (headless) {
        idleEnd.start();
        window.newDocument();
        window.waitForPlugins(5000);
        const int code = app.exec(); // never shown; no session, no first-start questions
        return code;
    }
    window.restoreSession();
    mark("session restored");
    if (!files.isEmpty())
        window.openFileArguments(files, readOnly);
    instance.setReceiving(true); // files of starts during this one's, after its own
    if (window.documentCount() == 0)
        window.newDocument();
    // Usually done by now; never long. Not at all for an empty document:
    // the plugins start after the window is shown.
    if (window.firstFrameNeedsPlugins())
        window.waitForPlugins(250);
    mark("plugins");
    window.show();
    mark("window shown");
    QTimer::singleShot(0, &app, [&] {
        mark("first events handled");
        if (timing)
            app.quit(); // no closeEvent: the session is not written
    });
    // The first start asks about Internet access and the file manager entries,
    // once the window is there.
    if (!timing) {
        QTimer::singleShot(800, &window, [&window] {
            window.offerNetworkMode();
            window.offerFileAssociations();
        });
    }
    if (wplus::diagnostics::enabled()) {
        // Late marks show whether the event loop was blocked (a mark far later than planned).
        for (const int ms : {1000, 3000, 10000})
            QTimer::singleShot(ms, &app, [ms] { wplus::diagnostics::log(QStringLiteral("timer planned for %1 ms").arg(ms)); });
    }
    const int code = app.exec();
    if (owner)
        wplus::SettingsProfiles(&settings).endTemporary(true); // temporary settings end with w+
    return code;
}
