#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "UserTools.h"

namespace assistant {

// An open document as the tools see it (wplus::OpenDocument without the plugin API's GUI types).
struct DocumentInfo
{
    QString filePath; // empty: unsaved
    QString name;
    QString formatId;
    bool active = false;
    bool modified = false;
    bool proposal = false;
};

// An entry of a document's outline or a match of a structure query (wplus::StructureEntry).
struct StructureItem
{
    QString label;
    QString detail;
    int depth = 0;
    qint64 line = -1; // 0-based
};

struct StructureResult
{
    bool ok = false;
    QString error;
    QString formatId;
    std::vector<StructureItem> items;
    bool truncated = false;
};

// A request of w+'s API menu (wplus::ApiRequestInfo, 1.46).
struct ApiRequestItem
{
    QString id;
    QString path; // "Group / Name"
    QString method;
    QString url;
    QStringList headers;
    QString body;
    QStringList parameters;
};

// A request sent through the API menu (wplus::ApiSendRequest).
struct ApiSend
{
    QString requestId; // a request of the menu; empty: the fields below
    QMap<QString, QString> values;
    QString method = QStringLiteral("GET");
    QString url;
    QStringList headers;
    QString body;
    QString contentType = QStringLiteral("application/json");
};

// Its answer (wplus::ApiSendAnswer): secret values as {{placeholders}}.
struct ApiAnswer
{
    bool sent = false;
    QString error;
    int status = 0;
    QString reason;
    QStringList headers;
    QByteArray body;
    bool binary = false;
    qint64 elapsedMs = 0;
    QString method;
    QString url;
};

// What the tools work on: w+ (through the plugin API) or a test's stand-in.
class ToolHost
{
public:
    virtual ~ToolHost() = default;
    virtual std::vector<DocumentInfo> documents() = 0;
    // An open document's text as the editor has it (unsaved changes too).
    virtual std::optional<QString> text(const QString &document) = 0;
    // The working copy of the proposal open for it.
    virtual std::optional<QString> proposal(const QString &document) = 0;
    // Shows `text` as the new version of `document` (a comparison the user decides on).
    virtual bool propose(const QString &document, const QString &text, const QString &title) = 0;
    // The outline (empty `path`) or the matches of a JSONPath/XPath query of an open document;
    // `done` at once or later (w+ 1.45).
    virtual void structure(const QString &document, const QString &path, int maxEntries,
                           std::function<void(const StructureResult &)> done)
    {
        Q_UNUSED(document);
        Q_UNUSED(path);
        Q_UNUSED(maxEntries);
        done({false, QStringLiteral("w+ gives no structure here.")});
    }
    // The API menu (w+ 1.46).
    virtual std::vector<ApiRequestItem> apiRequests() { return {}; }
    virtual QString apiEnvironment() { return {}; }
    virtual void sendApi(const ApiSend &request, std::function<void(const ApiAnswer &)> done)
    {
        Q_UNUSED(request);
        ApiAnswer answer;
        answer.error = QStringLiteral("w+ has no API menu here.");
        done(answer);
    }
    // Runs a command of w+'s menus; false when there is none or it is disabled.
    virtual bool runCommand(const QString &id)
    {
        Q_UNUSED(id);
        return false;
    }
    // Asks the user (`question`, with `details` to look at); `done(true)`: yes. Never asked: no.
    virtual void confirm(const QString &title, const QString &question, const QString &details, std::function<void(bool)> done)
    {
        Q_UNUSED(title);
        Q_UNUSED(question);
        Q_UNUSED(details);
        done(false);
    }
};

struct ToolResult
{
    QString text;
    bool error = false;
};

using ToolDone = std::function<void(const ToolResult &)>;

class GitRunner;

// The tools w+ gives a model: reading the open documents (with their unsaved
// changes) and files, searching them, and changing them only as proposals the user decides on
// in a comparison. The same tools for the Claude API (tool use) and Claude Code (MCP).
class ToolBox
{
public:
    explicit ToolBox(ToolHost &host);
    ~ToolBox();

    // The folder relative paths and files that are not open are read from (the project).
    void setFolder(const QString &folder) { m_folder = folder; }
    QString folder() const { return m_folder; }
    // Above the proposal side: "Proposal (opus)".
    void setProposalTitle(const QString &title) { m_title = title; }

    // name, description, input_schema (the Claude API's form; MCP calls the schema inputSchema):
    // w+'s own tools.
    static QJsonArray definitions();
    static QJsonArray mcpDefinitions(const QJsonArray &definitions = ToolBox::definitions());
    static QStringList builtInNames();
    // The user's tools (UserTools.h), after w+'s own in allDefinitions().
    void setUserTools(std::vector<UserTool> tools) { m_userTools = std::move(tools); }
    const std::vector<UserTool> &userTools() const { return m_userTools; }
    QJsonArray allDefinitions() const;
    // What the system prompt says about them.
    static QString instructions();

    // Runs a tool; `done` gets its result at once or later (git, the structure analysis), never
    // after the ToolBox is gone.
    void start(const QString &name, const QJsonObject &input, ToolDone done);
    // The tools that answer at once (all but git and the structure ones, which give an error here).
    ToolResult run(const QString &name, const QJsonObject &input);
    static bool answersLater(const QString &name); // w+'s own; the user's tools always answer later
    GitRunner &git() { return *m_git; }

    // Proposals made since the last call (the answer needs no comparison of its own then).
    int takeProposalCount();
    // Before the next question: what the user did with the proposals (edited the working copy,
    // took it over, took parts, discarded it), as a note for the model; empty: nothing new.
    QString feedback();
    void reset(); // a new chat

private:
    struct Resolved
    {
        QString key;   // what the host knows it by (a path, or an unsaved document's name)
        QString label; // for the model
        bool open = false;
        bool exists = false; // open, or a file on disk
    };
    Resolved resolve(const QString &document);
    // The text a change builds on: the open proposal, the editor's text, the file on disk.
    std::optional<QString> current(const Resolved &doc, QString *source);
    ToolResult listDocuments();
    ToolResult readDocument(const QJsonObject &input);
    ToolResult searchDocuments(const QJsonObject &input);
    ToolResult editDocument(const QJsonObject &input);
    ToolResult writeDocument(const QJsonObject &input);
    ToolResult proposeText(const Resolved &doc, const QString &text, const QString &before);
    void structure(const QJsonObject &input, bool query, ToolDone done);
    void runGit(const QString &name, const QJsonObject &input, ToolDone done);
    ToolResult listApiRequests();
    void sendApiRequest(const QJsonObject &input, ToolDone done);
    void runUserTool(const UserTool &tool, const QJsonObject &input, ToolDone done);
    // Sends through the API menu after the user allowed it (GET/HEAD once per chat, the rest
    // every time, unless `confirm` says otherwise).
    void sendAfterConsent(const ApiSend &request, const QString &method, const QString &shown, std::optional<bool> confirm,
                          ToolDone done);
    const ApiRequestItem *findApiRequest(const std::vector<ApiRequestItem> &requests, const QString &wanted) const;
    // The folder git runs in and the file (relative to it) for `path`; false (and `error`) when
    // there is none.
    bool gitTarget(const QString &path, QString *folder, QString *file, QString *error);

    struct Tracked
    {
        QString label;
        QString original; // the document before the first proposal
        QString proposed; // what the model last proposed (or the user's working copy it saw)
        bool newFile = false; // proposed as a new file
    };

    ToolHost &m_host;
    QString m_folder;
    QString m_title;
    QHash<QString, Tracked> m_tracked;
    int m_proposals = 0;
    std::unique_ptr<GitRunner> m_git;
    std::vector<UserTool> m_userTools;
    bool m_readsAllowed = false; // GET/HEAD requests allowed for this chat
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

// A short line diff ("-old" / "+new" with two lines of context), at most `maxLines` lines.
QString lineDiff(const QString &before, const QString &after, int maxLines = 200);

} // namespace assistant
