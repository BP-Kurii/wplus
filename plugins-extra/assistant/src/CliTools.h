#pragma once

// w+'s command line as tools for Claude Code: "wplus mcp" as a second MCP server next to
// the plugin's own. Off, a selection (reading and pointing: outline, JSONPath/XPath, error lists,
// search, comparisons, reverse engineering, point, wait) or every command w+ answers.
#include <QString>
#include <QStringList>

namespace assistant {

enum class CliTools { Off, Selection, All };

QString cliToolsName(CliTools tools);       // "off", "selection", "all"
CliTools cliToolsFrom(const QString &name); // unknown: Selection
// The tools of the selection, as "wplus mcp --tools" takes them.
QStringList cliSelection();
// The program for "wplus mcp": w+ itself (wplus.com beside it on Windows, a console program).
QString cliProgram(const QString &applicationFile);
// `config` (Claude Code's --mcp-config JSON with the plugin's server) with "wplus_cli" added;
// unchanged for Off or without a program.
QString withCliServer(const QString &config, CliTools tools, const QString &program);
// What the system prompt says about them (empty for Off).
QString cliInstructions(CliTools tools);

} // namespace assistant
