#include "FileAssociations.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <shellapi.h>
#  include <shlobj.h>
#else
#  include <QProcess>
#endif

namespace wplus {

namespace {

constexpr auto kProgId = "wplus.document";
constexpr auto kVerb = "wplus.edit";
constexpr auto kExe = "wplus.exe";

QString contextMenuKey(AssociationOptions::ContextMenu menu)
{
    switch (menu) {
    case AssociationOptions::ContextMenu::Off: return QStringLiteral("off");
    case AssociationOptions::ContextMenu::Types: return QStringLiteral("types");
    case AssociationOptions::ContextMenu::AllFiles: return QStringLiteral("all");
    }
    return {};
}

AssociationOptions::ContextMenu contextMenuFrom(const QString &key)
{
    if (key == QLatin1String("all"))
        return AssociationOptions::ContextMenu::AllFiles;
    if (key == QLatin1String("types"))
        return AssociationOptions::ContextMenu::Types;
    return AssociationOptions::ContextMenu::Off;
}

#ifdef Q_OS_WIN
QString nativeProgram(const QString &program) // the registry needs backslashes
{
    return QDir::toNativeSeparators(QFileInfo(program).absoluteFilePath());
}
#endif

#ifndef Q_OS_WIN
// ---------------------------------------------------------------- Linux helpers

bool writeText(const QString &path, const QByteArray &content, bool executable, QString *error)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size() || !file.commit()) {
        if (error)
            *error = QCoreApplication::translate("wplus::FileAssociations", "Cannot write %1").arg(path);
        return false;
    }
    if (executable)
        QFile::setPermissions(path, QFile::permissions(path) | QFile::ExeOwner | QFile::ExeUser | QFile::ExeGroup | QFile::ExeOther);
    return true;
}

// A desktop entry's Exec value: the program quoted, then the field code.
QString execLine(const QString &program, const QString &code)
{
    QString quoted = program;
    quoted.replace(QLatin1Char('\\'), QLatin1String("\\\\")).replace(QLatin1Char('"'), QLatin1String("\\\""));
    return QStringLiteral("\"%1\" %2").arg(quoted, code);
}

// Thunar's uca.xml: our <action> (marked by its unique-id) replaced or removed, the others kept.
QByteArray thunarActions(const QByteArray &existing, const QByteArray &ours)
{
    QByteArray xml = existing.isEmpty() ? QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<actions>\n</actions>\n") : existing;
    static const QRegularExpression action(QStringLiteral(R"(\s*<action>(?:(?!</action>).)*<unique-id>wplus-edit</unique-id>(?:(?!</action>).)*</action>)"),
                                           QRegularExpression::DotMatchesEverythingOption);
    QString text = QString::fromUtf8(xml);
    text.remove(action);
    if (!ours.isEmpty()) {
        const qsizetype end = text.lastIndexOf(QLatin1String("</actions>"));
        if (end >= 0)
            text.insert(end, QString::fromUtf8(ours));
    }
    return text.toUtf8();
}

// COSMIC Files' context_actions (a RON list): our entry (its step names `marker`) replaced or
// removed, the others kept.
QByteArray cosmicActions(const QByteArray &existing, const QString &marker, const QByteArray &ours)
{
    const QString text = QString::fromUtf8(existing).trimmed();
    QStringList entries;
    // The top-level "( ... )" groups of the list, strings respected.
    const qsizetype open = text.indexOf(QLatin1Char('['));
    if (open >= 0) {
        int depth = 0;
        bool inString = false;
        qsizetype start = -1;
        for (qsizetype i = open + 1; i < text.size(); ++i) {
            const QChar c = text.at(i);
            if (inString) {
                if (c == QLatin1Char('\\'))
                    ++i;
                else if (c == QLatin1Char('"'))
                    inString = false;
                continue;
            }
            if (c == QLatin1Char('"')) {
                inString = true;
            } else if (c == QLatin1Char('(')) {
                if (depth++ == 0)
                    start = i;
            } else if (c == QLatin1Char(')')) {
                if (--depth == 0 && start >= 0)
                    entries << text.mid(start, i - start + 1);
            }
        }
    }
    entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const QString &entry) { return entry.contains(marker); }),
                  entries.end());
    if (!ours.isEmpty())
        entries << QString::fromUtf8(ours);
    QString result = QStringLiteral("[\n");
    for (const QString &entry : entries)
        result += QStringLiteral("    ") + entry + QStringLiteral(",\n");
    result += QStringLiteral("]\n");
    return result.toUtf8();
}
#endif

} // namespace

FileAssociations::FileAssociations(QString root, QString program, QString configRoot, bool notifyShell)
    : m_root(std::move(root))
    , m_program(std::move(program))
    , m_configRoot(std::move(configRoot))
    , m_notify(notifyShell)
{
}

FileAssociations FileAssociations::forUser()
{
#ifdef Q_OS_WIN
    return FileAssociations(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes"), QCoreApplication::applicationFilePath(), {}, true);
#else
    return FileAssociations(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation),
                            QCoreApplication::applicationFilePath(),
                            QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation), true);
#endif
}

FileAssociations FileAssociations::forAllUsers()
{
#ifdef Q_OS_WIN
    return FileAssociations(QStringLiteral("HKEY_LOCAL_MACHINE\\Software\\Classes"), QCoreApplication::applicationFilePath(), {}, true);
#else
    return forUser(); // only per user on Linux
#endif
}

QList<std::pair<QString, QStringList>> FileAssociations::groups()
{
    const auto tr = [](const char *text) { return QCoreApplication::translate("wplus::FileAssociations", text); };
    return {
        {tr("Text and logs"), {"txt", "log", "md", "markdown", "csv", "tsv", "nfo", "diz"}},
        {tr("Data and configuration"), {"json", "yaml", "yml", "xml", "ini", "conf", "cfg", "toml", "properties", "env"}},
        {tr("Web"), {"html", "htm", "css", "js", "ts", "php", "svg"}},
        {tr("Scripts"), {"bat", "cmd", "ps1", "psm1", "sh", "bash", "nsi", "nsh", "py", "sql"}},
        {tr("Source code"), {"c", "h", "cpp", "hpp", "cs", "java", "go", "rs"}},
    };
}

QStringList FileAssociations::defaultExtensions()
{
    QStringList all;
    for (const auto &[group, extensions] : groups())
        all += extensions;
    return all;
}

QStringList FileAssociations::parseExtensions(const QString &text)
{
    QStringList result;
    for (QString part : text.split(QRegularExpression(QStringLiteral("[;,\\s]+")), Qt::SkipEmptyParts)) {
        part = part.trimmed().toLower();
        while (part.startsWith(QLatin1Char('.')) || part.startsWith(QLatin1Char('*')))
            part.remove(0, 1);
        static const QRegularExpression valid(QStringLiteral("^[a-z0-9_+-]{1,20}$"));
        if (valid.match(part).hasMatch() && !result.contains(part))
            result << part;
    }
    return result;
}

QString FileAssociations::mimeType(const QString &extension)
{
    static const QHash<QString, QString> types{
        {"txt", "text/plain"},          {"log", "text/x-log"},           {"md", "text/markdown"},
        {"markdown", "text/markdown"},  {"csv", "text/csv"},             {"tsv", "text/tab-separated-values"},
        {"json", "application/json"},   {"yaml", "application/x-yaml"},  {"yml", "application/x-yaml"},
        {"xml", "application/xml"},     {"ini", "text/x-ini"},           {"conf", "text/plain"},
        {"cfg", "text/plain"},          {"toml", "application/toml"},    {"properties", "text/x-java-properties"},
        {"html", "text/html"},          {"htm", "text/html"},            {"css", "text/css"},
        {"js", "application/javascript"}, {"ts", "text/x-typescript"},   {"php", "application/x-php"},
        {"svg", "image/svg+xml"},       {"sh", "application/x-shellscript"}, {"bash", "application/x-shellscript"},
        {"py", "text/x-python"},        {"sql", "application/sql"},      {"c", "text/x-csrc"},
        {"h", "text/x-chdr"},           {"cpp", "text/x-c++src"},        {"hpp", "text/x-c++hdr"},
        {"cs", "text/x-csharp"},        {"java", "text/x-java"},         {"go", "text/x-go"},
        {"rs", "text/rust"},            {"bat", "application/x-bat"},    {"cmd", "application/x-bat"},
        {"ps1", "application/x-powershell"}, {"nsi", "text/x-nsis"},     {"nsh", "text/x-nsis"},
    };
    return types.value(extension.toLower());
}

#ifdef Q_OS_WIN
// ================================================================ Windows

bool FileAssociations::apply(const AssociationOptions &options, QString *error)
{
    if (!remove(error))
        return false;
    QSettings classes(m_root, QSettings::NativeFormat);
    const QString program = nativeProgram(m_program);
    const QString command = QStringLiteral("\"%1\" \"%2\"").arg(program, QStringLiteral("%1"));
    const QString icon = QStringLiteral("\"%1\",0").arg(program);
    const QString menuText = options.menuText.isEmpty() ? QStringLiteral("Edit with w+") : options.menuText;

    // The program and its document type (what "Open with" shows); also where w+ notes what it
    // registered, so removing takes exactly that away.
    const QString app = QStringLiteral("Applications/%1").arg(QLatin1String(kExe));
    classes.setValue(app + QStringLiteral("/FriendlyAppName"), QStringLiteral("w+"));
    classes.setValue(app + QStringLiteral("/DefaultIcon/Default"), icon);
    classes.setValue(app + QStringLiteral("/shell/open/command/Default"), command);
    const QString progId = QLatin1String(kProgId);
    classes.setValue(progId + QStringLiteral("/Default"), QStringLiteral("w+ document"));
    classes.setValue(progId + QStringLiteral("/DefaultIcon/Default"), icon);
    classes.setValue(progId + QStringLiteral("/shell/open/command/Default"), command);
    classes.setValue(progId + QStringLiteral("/WplusExtensions"), options.extensions.join(QLatin1Char(';')));
    classes.setValue(progId + QStringLiteral("/WplusContextMenu"), contextMenuKey(options.contextMenu));
    classes.setValue(progId + QStringLiteral("/WplusOpenWith"), options.openWith ? 1 : 0);
    classes.setValue(progId + QStringLiteral("/WplusMenuText"), menuText);

    for (const QString &extension : options.extensions) {
        if (options.openWith) {
            // Listed in "Open with" next to the default program, which stays as it is.
            classes.setValue(QStringLiteral(".%1/OpenWithProgids/%2").arg(extension, progId), QString());
            classes.setValue(QStringLiteral("%1/SupportedTypes/.%2").arg(app, extension), QString());
        }
        if (options.contextMenu == AssociationOptions::ContextMenu::Types) {
            const QString verb = QStringLiteral("SystemFileAssociations/.%1/shell/%2").arg(extension, QLatin1String(kVerb));
            classes.setValue(verb + QStringLiteral("/Default"), menuText);
            classes.setValue(verb + QStringLiteral("/Icon"), icon);
            classes.setValue(verb + QStringLiteral("/command/Default"), command);
        }
    }
    if (options.contextMenu == AssociationOptions::ContextMenu::AllFiles) {
        const QString verb = QStringLiteral("*/shell/%1").arg(QLatin1String(kVerb));
        classes.setValue(verb + QStringLiteral("/Default"), menuText);
        classes.setValue(verb + QStringLiteral("/Icon"), icon);
        classes.setValue(verb + QStringLiteral("/command/Default"), command);
    }
    classes.sync();
    if (classes.status() != QSettings::NoError) {
        if (error)
            *error = QCoreApplication::translate("wplus::FileAssociations", "The registry could not be written (%1).").arg(m_root);
        return false;
    }
    if (m_notify)
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

bool FileAssociations::remove(QString *error)
{
    QSettings classes(m_root, QSettings::NativeFormat);
    const AssociationState before = state();
    // What was noted, and in any case the usual types (older or partial registrations).
    QStringList extensions = before.options.extensions;
    for (const QString &extension : defaultExtensions())
        if (!extensions.contains(extension))
            extensions << extension;
    for (const QString &extension : extensions) {
        classes.remove(QStringLiteral(".%1/OpenWithProgids/%2").arg(extension, QLatin1String(kProgId)));
        classes.remove(QStringLiteral("SystemFileAssociations/.%1/shell/%2").arg(extension, QLatin1String(kVerb)));
    }
    classes.remove(QStringLiteral("*/shell/%1").arg(QLatin1String(kVerb)));
    classes.remove(QStringLiteral("Applications/%1").arg(QLatin1String(kExe)));
    classes.remove(QLatin1String(kProgId));
    classes.sync();
    if (classes.status() != QSettings::NoError) {
        if (error)
            *error = QCoreApplication::translate("wplus::FileAssociations", "The registry could not be written (%1).").arg(m_root);
        return false;
    }
    if (m_notify && before.registered)
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

AssociationState FileAssociations::state() const
{
    QSettings classes(m_root, QSettings::NativeFormat);
    AssociationState state;
    const QString progId = QLatin1String(kProgId);
    const QString command = classes.value(progId + QStringLiteral("/shell/open/command/Default")).toString();
    const bool allFiles = classes.contains(QStringLiteral("*/shell/%1/command/Default").arg(QLatin1String(kVerb)));
    state.registered = !command.isEmpty() || allFiles;
    // "C:\...\wplus.exe" "%1" -> the program
    static const QRegularExpression quoted(QStringLiteral("^\"([^\"]+)\""));
    QString source = command.isEmpty() ? classes.value(QStringLiteral("*/shell/%1/command/Default").arg(QLatin1String(kVerb))).toString() : command;
    if (const QRegularExpressionMatch m = quoted.match(source); m.hasMatch())
        state.program = m.captured(1);
    state.options.extensions = classes.value(progId + QStringLiteral("/WplusExtensions")).toString().split(QLatin1Char(';'), Qt::SkipEmptyParts);
    state.options.contextMenu = allFiles ? AssociationOptions::ContextMenu::AllFiles
                                         : contextMenuFrom(classes.value(progId + QStringLiteral("/WplusContextMenu")).toString());
    state.options.openWith = classes.value(progId + QStringLiteral("/WplusOpenWith"), 0).toInt() != 0;
    state.options.menuText = classes.value(progId + QStringLiteral("/WplusMenuText")).toString();
    return state;
}

QStringList FileAssociations::elevatedArguments(const AssociationOptions &options, bool removeOnly)
{
    QStringList arguments{QStringLiteral("--file-associations"), removeOnly ? QStringLiteral("remove") : QStringLiteral("apply"),
                          QStringLiteral("--all-users")};
    if (!removeOnly) {
        arguments << QStringLiteral("--extensions=") + options.extensions.join(QLatin1Char(','))
                  << QStringLiteral("--context-menu=") + contextMenuKey(options.contextMenu)
                  << QStringLiteral("--open-with=") + (options.openWith ? QStringLiteral("1") : QStringLiteral("0"))
                  << QStringLiteral("--menu-text=") + options.menuText;
    }
    return arguments;
}

int FileAssociations::runFromCommandLine(const QStringList &arguments)
{
    // wplus.exe --file-associations apply|remove --all-users [--extensions=a,b] [--context-menu=all|types|off]
    //           [--open-with=1|0] [--menu-text=...]
    const qsizetype at = arguments.indexOf(QStringLiteral("--file-associations"));
    if (at < 0 || at + 1 >= arguments.size())
        return 2;
    const bool removeOnly = arguments.at(at + 1) == QLatin1String("remove");
    AssociationOptions options;
    for (const QString &argument : arguments) {
        if (argument.startsWith(QLatin1String("--extensions=")))
            options.extensions = parseExtensions(argument.mid(13));
        else if (argument.startsWith(QLatin1String("--context-menu=")))
            options.contextMenu = contextMenuFrom(argument.mid(15));
        else if (argument.startsWith(QLatin1String("--open-with=")))
            options.openWith = argument.mid(12) == QLatin1String("1");
        else if (argument.startsWith(QLatin1String("--menu-text=")))
            options.menuText = argument.mid(12);
    }
    FileAssociations target = arguments.contains(QStringLiteral("--all-users")) ? forAllUsers() : forUser();
    return (removeOnly ? target.remove() : target.apply(options)) ? 0 : 1;
}

bool FileAssociations::runElevated(const AssociationOptions &options, bool removeOnly, QString *error)
{
    QStringList quoted;
    for (QString argument : elevatedArguments(options, removeOnly)) {
        argument.replace(QLatin1Char('"'), QLatin1String("\\\""));
        quoted << QStringLiteral("\"%1\"").arg(argument);
    }
    const std::wstring program = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
    const std::wstring parameters = quoted.join(QLatin1Char(' ')).toStdWString();
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.lpVerb = L"runas"; // the UAC prompt
    info.lpFile = program.c_str();
    info.lpParameters = parameters.c_str();
    info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&info) || !info.hProcess) {
        if (error)
            *error = GetLastError() == ERROR_CANCELLED
                         ? QCoreApplication::translate("wplus::FileAssociations", "Administrator rights were not given.")
                         : QCoreApplication::translate("wplus::FileAssociations", "w+ could not be started with administrator rights.");
        return false;
    }
    WaitForSingleObject(info.hProcess, 60000);
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    if (code != 0 && error)
        *error = QCoreApplication::translate("wplus::FileAssociations", "Registering for all users failed.");
    return code == 0;
}

#else
// ================================================================ Linux (and other Unix desktops)

bool FileAssociations::apply(const AssociationOptions &options, QString *error)
{
    if (!remove(error))
        return false;
    const QString program = QFileInfo(m_program).absoluteFilePath();
    const QString menuText = options.menuText.isEmpty() ? QStringLiteral("Edit with w+") : options.menuText;
    const QString data = m_root;
    const QString config = m_configRoot.isEmpty() ? m_root : m_configRoot;
    const bool all = options.contextMenu == AssociationOptions::ContextMenu::AllFiles;
    QStringList mimeTypes;
    for (const QString &extension : options.extensions) {
        const QString type = mimeType(extension);
        if (!type.isEmpty() && !mimeTypes.contains(type))
            mimeTypes << type;
    }
    QStringList patterns;
    for (const QString &extension : options.extensions)
        patterns << QStringLiteral("*.") + extension;

    // "Open with" (GNOME, KDE, COSMIC, Xfce ...): an application entry for the types. It does not
    // touch mimeapps.list, so no default program changes.
    QByteArray desktop = "[Desktop Entry]\nType=Application\nName=w+\nGenericName=Text Editor\n"
                         "Comment=Editor for text, JSON, YAML, XML, Markdown and logs\n";
    desktop += "Exec=" + execLine(program, QStringLiteral("%F")).toUtf8() + "\n";
    desktop += "Icon=wplus\nTerminal=false\nCategories=Utility;TextEditor;\nX-WPlus-Registration=1\n";
    desktop += "X-WPlus-Extensions=" + options.extensions.join(QLatin1Char(';')).toUtf8() + "\n";
    desktop += "X-WPlus-ContextMenu=" + contextMenuKey(options.contextMenu).toUtf8() + "\n";
    desktop += "X-WPlus-OpenWith=" + QByteArray(options.openWith ? "1" : "0") + "\n";
    if (options.openWith && !mimeTypes.isEmpty())
        desktop += "MimeType=" + mimeTypes.join(QLatin1Char(';')).toUtf8() + ";\n";
    else
        desktop += "NoDisplay=false\n";
    if (!writeText(data + QStringLiteral("/applications/wplus.desktop"), desktop, false, error))
        return false;

    if (options.contextMenu != AssociationOptions::ContextMenu::Off) {
        // Nautilus (GNOME, Ubuntu) and Caja (MATE): scripts get the selected files as arguments.
        const QByteArray script = "#!/bin/sh\n# w+ (wplus-edit)\nexec " + execLine(program, QStringLiteral("\"$@\"")).toUtf8() + "\n";
        if (!writeText(data + QStringLiteral("/nautilus/scripts/") + menuText, script, true, error)
            || !writeText(config + QStringLiteral("/caja/scripts/") + menuText, script, true, error))
            return false;
        // Nemo (Cinnamon)
        QByteArray nemo = "[Nemo Action]\nName=" + menuText.toUtf8() + "\nExec=" + execLine(program, QStringLiteral("%F")).toUtf8()
                          + "\nIcon-Name=wplus\nSelection=notnone\n";
        nemo += all ? QByteArray("Extensions=any;\n") : "Extensions=" + options.extensions.join(QLatin1Char(';')).toUtf8() + ";\n";
        if (!writeText(data + QStringLiteral("/nemo/actions/wplus-edit.nemo_action"), nemo, false, error))
            return false;
        // Dolphin (KDE); KDE 6 wants service menus executable.
        QByteArray dolphin = "[Desktop Entry]\nType=Service\nX-KDE-ServiceTypes=KonqPopupMenu/Plugin\nActions=wplusEdit;\n";
        dolphin += all || mimeTypes.isEmpty() ? QByteArray("MimeType=all/allfiles;\n") : "MimeType=" + mimeTypes.join(QLatin1Char(';')).toUtf8() + ";\n";
        dolphin += "\n[Desktop Action wplusEdit]\nName=" + menuText.toUtf8() + "\nIcon=wplus\nExec=" + execLine(program, QStringLiteral("%F")).toUtf8() + "\n";
        if (!writeText(data + QStringLiteral("/kio/servicemenus/wplus-edit.desktop"), dolphin, true, error))
            return false;
        // Thunar (Xfce): an action in uca.xml, next to the user's own.
        const QString uca = config + QStringLiteral("/Thunar/uca.xml");
        QFile existing(uca);
        QByteArray before;
        if (existing.open(QIODevice::ReadOnly))
            before = existing.readAll();
        existing.close();
        QByteArray action = "<action>\n\t<icon>wplus</icon>\n\t<name>" + menuText.toHtmlEscaped().toUtf8()
                            + "</name>\n\t<unique-id>wplus-edit</unique-id>\n\t<command>"
                            + execLine(program, QStringLiteral("%F")).toHtmlEscaped().toUtf8()
                            + "</command>\n\t<description></description>\n\t<patterns>"
                            + (all ? QByteArray("*") : patterns.join(QLatin1Char(';')).toUtf8())
                            + "</patterns>\n\t<other-files/>\n\t<text-files/>\n</action>\n";
        if (!writeText(uca, thunarActions(before, action), false, error))
            return false;
        // COSMIC Files: context_actions (RON); no filter by type, read when COSMIC Files starts.
        const QString cosmic = config + QStringLiteral("/cosmic/com.system76.CosmicFiles/v1/context_actions");
        QFile cosmicFile(cosmic);
        QByteArray cosmicBefore;
        if (cosmicFile.open(QIODevice::ReadOnly))
            cosmicBefore = cosmicFile.readAll();
        cosmicFile.close();
        QString step = execLine(program, QStringLiteral("%F"));
        step.replace(QLatin1Char('\\'), QLatin1String("\\\\")).replace(QLatin1Char('"'), QLatin1String("\\\""));
        QString name = menuText;
        name.replace(QLatin1Char('\\'), QLatin1String("\\\\")).replace(QLatin1Char('"'), QLatin1String("\\\""));
        const QByteArray entry = QStringLiteral("(\n        name: \"%1\",\n        confirm: false,\n        selection: Files,\n"
                                                "        steps: [\n            \"%2\",\n        ],\n    )")
                                     .arg(name, step)
                                     .toUtf8();
        if (!writeText(cosmic, cosmicActions(cosmicBefore, program, entry), false, error))
            return false;
    }
    if (m_notify)
        QProcess::startDetached(QStringLiteral("update-desktop-database"), {data + QStringLiteral("/applications")});
    return true;
}

bool FileAssociations::remove(QString *error)
{
    Q_UNUSED(error)
    const AssociationState before = state();
    const QString data = m_root;
    const QString config = m_configRoot.isEmpty() ? m_root : m_configRoot;
    QFile::remove(data + QStringLiteral("/applications/wplus.desktop"));
    QFile::remove(data + QStringLiteral("/nemo/actions/wplus-edit.nemo_action"));
    QFile::remove(data + QStringLiteral("/kio/servicemenus/wplus-edit.desktop"));
    // The scripts carry the menu text as their name: find them by their marker line.
    for (const QString &folder : {data + QStringLiteral("/nautilus/scripts"), config + QStringLiteral("/caja/scripts")}) {
        for (const QFileInfo &file : QDir(folder).entryInfoList(QDir::Files)) {
            QFile script(file.filePath());
            if (file.size() < 4096 && script.open(QIODevice::ReadOnly) && script.readAll().contains("# w+ (wplus-edit)")) {
                script.close();
                QFile::remove(file.filePath());
            }
        }
    }
    const QString uca = config + QStringLiteral("/Thunar/uca.xml");
    QFile thunar(uca);
    if (thunar.open(QIODevice::ReadOnly)) {
        const QByteArray content = thunar.readAll();
        thunar.close();
        if (content.contains("wplus-edit"))
            writeText(uca, thunarActions(content, {}), false, nullptr);
    }
    const QString cosmic = config + QStringLiteral("/cosmic/com.system76.CosmicFiles/v1/context_actions");
    QFile cosmicFile(cosmic);
    if (cosmicFile.open(QIODevice::ReadOnly)) {
        const QByteArray content = cosmicFile.readAll();
        cosmicFile.close();
        const QString program = before.program.isEmpty() ? QFileInfo(m_program).absoluteFilePath() : before.program;
        if (content.contains(program.toUtf8()))
            writeText(cosmic, cosmicActions(content, program, {}), false, nullptr);
    }
    if (m_notify && before.registered)
        QProcess::startDetached(QStringLiteral("update-desktop-database"), {data + QStringLiteral("/applications")});
    return true;
}

AssociationState FileAssociations::state() const
{
    AssociationState state;
    QFile desktop(m_root + QStringLiteral("/applications/wplus.desktop"));
    if (!desktop.open(QIODevice::ReadOnly))
        return state;
    const QString text = QString::fromUtf8(desktop.readAll());
    if (!text.contains(QLatin1String("X-WPlus-Registration=1")))
        return state;
    state.registered = true;
    const auto value = [&](const QString &key) {
        const QRegularExpression line(QStringLiteral("^%1=(.*)$").arg(QRegularExpression::escape(key)), QRegularExpression::MultilineOption);
        return line.match(text).captured(1).trimmed();
    };
    static const QRegularExpression exec(QStringLiteral("^Exec=\"((?:[^\"\\\\]|\\\\.)*)\""), QRegularExpression::MultilineOption);
    state.program = exec.match(text).captured(1).replace(QLatin1String("\\\""), QLatin1String("\"")).replace(QLatin1String("\\\\"), QLatin1String("\\"));
    state.options.extensions = value(QStringLiteral("X-WPlus-Extensions")).split(QLatin1Char(';'), Qt::SkipEmptyParts);
    state.options.contextMenu = contextMenuFrom(value(QStringLiteral("X-WPlus-ContextMenu")));
    state.options.openWith = value(QStringLiteral("X-WPlus-OpenWith")) == QLatin1String("1");
    return state;
}
#endif

} // namespace wplus
