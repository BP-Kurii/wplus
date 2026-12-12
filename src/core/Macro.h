#pragma once

#include "core/SearchPattern.h"
#include "core/wplus_core_export.h"

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QString>

#include <optional>
#include <vector>

namespace wplus {

// One step of a recorded macro.
struct WPLUS_CORE_EXPORT MacroStep
{
    enum class Kind {
        Command, // a menu command by id (`name`)
        Key,     // a key the editor handles itself (`name`: QKeySequence PortableText, "Ctrl+Left")
        Text,    // typed text (`text`)
        Search,  // find next/previous, replace or replace all with the dialog's settings
        Run      // a program (`text`: the command line, with $(VARIABLES))
    };
    enum class SearchOp { FindNext, FindPrevious, Replace, ReplaceAll };

    Kind kind = Kind::Command;
    QString name;
    QString text;
    // Search
    SearchOp searchOp = SearchOp::FindNext;
    SearchQuery query;
    QString replacement;
    bool wrapAround = true;
    // Run
    QString workingDirectory; // empty: $(PROJECT_DIR), else the file's folder
    bool shell = false;       // through cmd.exe /c or /bin/sh -c (built-in commands, pipes)
    bool saveAll = true;      // save the modified documents first
    bool stopOnError = true;  // an exit code other than 0 ends the macro

    QJsonObject toJson() const;
    static std::optional<MacroStep> fromJson(const QJsonObject &object);
    bool operator==(const MacroStep &) const = default;
};

enum class MacroScope { Global, Project, Folder, File };

struct WPLUS_CORE_EXPORT Macro
{
    QString name;
    MacroScope scope = MacroScope::Global;
    QString path; // the project's or folder's folder, the file; empty for Global
    std::vector<MacroStep> steps;

    // The command id (QAction object name), so a shortcut stays with the macro:
    // "macro:global:Build", "macro:/home/me/project:Build".
    QString commandId() const;
    bool hasRun() const;
    QJsonObject toJson() const;
    static std::optional<Macro> fromJson(const QJsonObject &object);
};

WPLUS_CORE_EXPORT QString macroScopeKey(MacroScope scope);       // "global", "project", "folder", "file"
WPLUS_CORE_EXPORT MacroScope macroScopeFromKey(const QString &key);

// How values go into a command line. A file name like "a&calc.txt" or a selection with
// "; rm" must stay one argument: each value is quoted for where it stands (bare, or inside
// quotes the user wrote around the variable).
enum class MacroQuoting {
    None,         // as they are (a working folder)
    PosixShell,   // /bin/sh -c: '...' bare, \-escaped inside "...", '\'' inside '...'
    WindowsShell, // cmd.exe /c: "..." bare; quotes and line breaks of the value are left out
    Arguments,    // QProcess::splitCommand: "..." bare, a quote as three quotes
};

// Replaces $(NAME) by vars["NAME"]; unknown names stay as they are. $$ is a single $.
WPLUS_CORE_EXPORT QString expandMacroVariables(const QString &text, const QHash<QString, QString> &vars,
                                               MacroQuoting quoting = MacroQuoting::None);

// The user's macros in the data folder (`<data>/macros`), never in the projects themselves:
// global.json, folders/<path>.json (project and folder macros of one folder) and
// files/<path>.json, named after the path like "-home-me-project.json"; the path itself is
// stored inside. A folder that moved leaves its macros "orphaned" (the manage dialog shows
// them and lets the user give them a new folder).
class WPLUS_CORE_EXPORT MacroStore
{
public:
    explicit MacroStore(QString folder);

    QString folder() const { return m_folder; }
    std::vector<Macro> all() const;
    // The macros for a document (`filePath` empty: an unsaved one): its file's, those of the
    // folders above it (the nearer first), then the global ones. A name used by a nearer
    // scope hides the same name farther away.
    std::vector<Macro> availableFor(const QString &filePath) const;
    // Adds or replaces (same scope, path and name; `previous` names the macro being edited).
    bool save(const Macro &macro, QString *error = nullptr, const Macro *previous = nullptr);
    bool remove(const Macro &macro, QString *error = nullptr);

    static QString fileNameFor(const QString &path); // "/home/me/x" -> "-home-me-x.json"

private:
    QString fileFor(const Macro &macro) const;
    std::vector<Macro> readFile(const QString &file, QString *storedPath = nullptr) const;
    bool writeFile(const QString &file, const QString &path, const std::vector<Macro> &macros, QString *error) const;

    QString m_folder;
};

} // namespace wplus
