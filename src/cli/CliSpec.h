#pragma once

// The command line of w+: every command in one table. The command line program parses
// with it, the window checks that it answers every command, `wplus help` and `wplus commands
// --json` describe it, and CLI.md is generated from it (tst_cli checks that it is current).
// QtCore only: also built into the small console program wplus.com on Windows.

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <vector>

namespace wplus::cli {

// What a command may do: Read only reads; Change changes documents, views or settings (one undo
// step per command); Danger may lose data or reach outside (asks the user in w+ first).
enum class Level { Read, Change, Danger };

enum class ParamType {
    String,  // --name value
    Integer, // --name 12
    Flag,    // --name (true)
    Text,    // like String; "-" reads standard input (long texts, line breaks)
};

struct Param
{
    QString name;
    ParamType type = ParamType::String;
    bool positional = false; // given without --name, in this order
    QString help;
    bool required = false;
};

struct Command
{
    QString id;      // "doc.read": the words joined by dots
    Level level = Level::Read;
    QString summary; // one line
    QString details; // a paragraph (may be empty)
    std::vector<Param> params;
    bool targetsDocument = false; // takes --doc (default: the active tab)
    bool local = false;           // answered by the command line itself, without w+
    bool streams = false;         // w+ sends events ({"event": ...} lines) before the answer (watch)
    QString words() const { return QString(id).replace(QLatin1Char('.'), QLatin1Char(' ')); }
};

const std::vector<Command> &commands();
const Command *find(const QString &id);
QString levelName(Level level);

// Whether a start of w+ is a command line rather than files to open: the first argument is a
// command word ("doc", "edit", ...) or --version/--help.
bool isCommandLine(const QStringList &arguments);

// Exit codes of the command line.
enum ExitCode {
    ExitOk = 0,
    ExitFailed = 1,      // w+ could not do it (no such document, line out of range ...)
    ExitUsage = 2,       // a mistake in the command line itself
    ExitUnreachable = 3, // no w+ answered (not started, --no-start, timeout)
    ExitRefused = 4,     // remote control is switched off, or the user said no
};

struct Parsed
{
    const Command *command = nullptr;
    QJsonObject args;
    bool json = false;
    bool noStart = false;
    bool headless = false; // the headless w+ (its own, invisible; started with --headless)
    int timeoutMs = 120000;
    QString error;     // a usage mistake (ExitUsage)
    QString helpTopic; // "help <topic>"
};
// `arguments` without the program; `readStandardInput` gives the text for a "-" value.
Parsed parse(const QStringList &arguments, const std::function<QString()> &readStandardInput);

// The usage of all commands, or of one ("doc read").
QString helpText(const QString &topic = {});
// All commands as JSON (for programs and AI tools).
QJsonObject schema();

// MCP: every command w+ answers as a tool ("doc.read" is "doc_read") with a JSON
// Schema of its arguments, and a tool call back into a command with typed arguments; nullptr
// with `problem` set when the name or an argument is wrong.
// `only`: tool names, "re_*" for all starting so (wplus mcp --tools); empty: all.
QJsonArray mcpTools(const QStringList &only = {});
const Command *mcpCommand(const QString &tool, const QJsonObject &arguments, QJsonObject *args, QString *problem,
                          const QStringList &only = {});
// CLI.md.
QString markdown();
// An answer's result as text: a "text" member alone as it is; otherwise "name: value" lines and
// one line per entry of a list.
QString formatText(const QJsonValue &result);

} // namespace wplus::cli
