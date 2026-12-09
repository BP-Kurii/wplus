#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>
#include <vector>

namespace assistant {

// A tool the user described in JSON (no scripts): an HTTP request template sent
// through w+'s API menu, a request of the API menu, or a w+ command. In the plugin's data folder
// (`tools/*.json`), one tool, an array of them or {"tools": [...]} per file:
//
//   {"name": "get_ticket", "description": "Reads a Jira ticket",
//    "parameters": {"id": {"type": "string", "description": "e.g. ABC-12"}}, "required": ["id"],
//    "request": {"method": "GET", "url": "{{jiraUrl}}/rest/api/2/issue/{id}",
//                "headers": {"Accept": "application/json"}, "body": ""}}
//   {"name": "list_users", "description": "...", "api": "Users / List users"}
//   {"name": "sort_keys", "description": "Sorts the keys of the document in front", "command": "sortKeys"}
//
// The model's arguments fill {name} (parameters) like an API-menu request's parameters;
// {{variables}} come from the API menu's active environment. "confirm": true asks every time,
// false never; without it GET/HEAD requests are allowed once per chat and everything else is
// asked every time (commands too).
struct UserTool
{
    enum class Kind { Request, Api, Command };
    QString name;
    QString description;
    QJsonObject inputSchema; // {"type": "object", "properties": ..., "required": [...]}
    Kind kind = Kind::Request;
    // Request
    QString method = QStringLiteral("GET");
    QString url;
    QStringList headers; // "Name: value"
    QString body;
    QString contentType = QStringLiteral("application/json");
    // Api: a request of the API menu, by its id or path ("Group / Name")
    QString api;
    // Command: a w+ command id (View > Command Palette lists them)
    QString command;
    std::optional<bool> confirm;
    QString file; // where it was defined
};

// The tools of every *.json file in `folder` (sorted by file name); problems name the file.
// Names must be letters, digits, "_" or "-" (at most 64) and differ from `reserved` and
// each other.
std::vector<UserTool> loadUserTools(const QString &folder, const QStringList &reserved, QStringList *problems);
// One file's tools (for tests and the loader).
std::vector<UserTool> parseUserTools(const QByteArray &json, const QString &file, const QStringList &reserved, QStringList *problems);

} // namespace assistant
