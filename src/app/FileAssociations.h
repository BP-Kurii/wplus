#pragma once

#include <QString>
#include <QStringList>

namespace wplus {

// What w+ adds to the file manager. w+ never becomes the default program of a file
// type: it only appears in "Open with" and, as "Edit with w+", in the context menu.
struct AssociationOptions
{
    enum class ContextMenu { Off, Types, AllFiles };
    QStringList extensions;                         // "txt", "json" (lower case, no dot)
    ContextMenu contextMenu = ContextMenu::AllFiles; // "Edit with w+": for all files, the types, or not
    bool openWith = true;                           // listed in "Open with" for the types
    QString menuText;                               // the context menu entry, e.g. "Edit with w+"
};

// What is registered now (read back from the registry or the files).
struct AssociationState
{
    bool registered = false;   // anything of w+ is there
    QString program;           // the program the entries start (may be an old location)
    AssociationOptions options; // as it was registered
};

// Registers and removes w+ in the file manager.
// - Windows: the registry below `root` ("HKEY_CURRENT_USER\\Software\\Classes" for the user,
//   "HKEY_LOCAL_MACHINE\\Software\\Classes" for all users; tests use a key of their own):
//   Applications\wplus.exe and the ProgId wplus.document ("Open with"), .ext\OpenWithProgids,
//   *\shell\wplus.edit or SystemFileAssociations\.ext\shell\wplus.edit (context menu). The
//   default value of an extension is never written.
// - Linux: below `root` (~/.local/share) applications/wplus.desktop ("Open with" by MIME type)
//   and the context menus of Nautilus, Nemo and Dolphin; below `configRoot` (~/.config) the
//   ones of Caja and Thunar (uca.xml, other actions are kept).
class FileAssociations
{
public:
    FileAssociations(QString root, QString program, QString configRoot = {}, bool notifyShell = false);
    // For the user, or (Windows) all users; the program is this executable.
    static FileAssociations forUser();
    static FileAssociations forAllUsers();

    // Replaces what was registered before with `options`.
    bool apply(const AssociationOptions &options, QString *error = nullptr);
    // Removes everything w+ registered (one click).
    bool remove(QString *error = nullptr);
    AssociationState state() const;

    // The file types offered, by group ("Text": txt, log, md ...).
    static QList<std::pair<QString, QStringList>> groups();
    static QStringList defaultExtensions();
    // "TXT; .json , md" -> {"txt", "json", "md"}
    static QStringList parseExtensions(const QString &text);
    // Linux: the MIME type of an extension (for the .desktop file); empty if unknown.
    static QString mimeType(const QString &extension);

#ifdef Q_OS_WIN
    // All users: runs `program --file-associations ...` with administrator rights (UAC) and
    // waits for it. False if it was refused or failed.
    static bool runElevated(const AssociationOptions &options, bool removeOnly, QString *error = nullptr);
    // The command line of that helper process, and its handling in main().
    static QStringList elevatedArguments(const AssociationOptions &options, bool removeOnly);
    static int runFromCommandLine(const QStringList &arguments);
#endif

private:
    QString m_root;
    QString m_program;
    QString m_configRoot;
    bool m_notify;
};

} // namespace wplus
