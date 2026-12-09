#include "Tools.h"

#include "GitTools.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>

#include <algorithm>

namespace assistant {

namespace {

constexpr int kReadLimit = 2000;       // lines read_document gives at once
constexpr int kOutlineLimit = 500;     // outline entries at once
constexpr int kQueryLimit = 200;       // matches of a structure query
constexpr int kLogLimit = 100;         // commits of git_log
constexpr qint64 kDiskLimit = 2 << 20; // bytes of a file that is not open

QString normalized(QString text)
{
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    return text;
}

// The same file by path, also when it does not exist (QFileInfo's == compares canonical paths,
// which are empty for missing files).
bool samePath(const QString &a, const QString &b)
{
#ifdef Q_OS_WIN
    constexpr Qt::CaseSensitivity sensitivity = Qt::CaseInsensitive;
#else
    constexpr Qt::CaseSensitivity sensitivity = Qt::CaseSensitive;
#endif
    return QDir::cleanPath(QFileInfo(a).absoluteFilePath()).compare(QDir::cleanPath(QFileInfo(b).absoluteFilePath()), sensitivity) == 0;
}

QJsonObject stringProperty(const QString &description)
{
    return {{QStringLiteral("type"), QStringLiteral("string")}, {QStringLiteral("description"), description}};
}

QJsonObject schema(const QJsonObject &properties, const QStringList &required)
{
    return {{QStringLiteral("type"), QStringLiteral("object")},
            {QStringLiteral("properties"), properties},
            {QStringLiteral("required"), QJsonArray::fromStringList(required)},
            {QStringLiteral("additionalProperties"), false}};
}

QJsonObject tool(const QString &name, const QString &description, const QJsonObject &inputSchema)
{
    return {{QStringLiteral("name"), name}, {QStringLiteral("description"), description}, {QStringLiteral("input_schema"), inputSchema}};
}

QJsonObject integerProperty(const QString &description)
{
    return {{QStringLiteral("type"), QStringLiteral("integer")}, {QStringLiteral("description"), description}};
}

} // namespace

QJsonArray ToolBox::definitions()
{
    const QJsonObject document = stringProperty(QStringLiteral(
        "A document: its path (absolute, or relative to the project folder), or the name of an open unsaved document "
        "(\"New 1\"); empty: the document in front"));
    return {
        tool(QStringLiteral("list_documents"),
             QStringLiteral("Lists the documents open in w+: path or name, language, which one is in front, unsaved changes, "
                            "open proposals."),
             schema({}, {})),
        tool(QStringLiteral("read_document"),
             QStringLiteral("Reads a document with line numbers. Open documents are read as the editor has them, with unsaved "
                            "changes; a document with an open proposal is read as that proposal (the working copy the user may "
                            "have edited); other files from disk. Use offset and limit for parts of long ones."),
             schema({{QStringLiteral("document"), document},
                     {QStringLiteral("offset"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")},
                                                            {QStringLiteral("description"), QStringLiteral("First line (1-based)")}}},
                     {QStringLiteral("limit"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")},
                                                           {QStringLiteral("description"), QStringLiteral("Number of lines (default 2000)")}}}},
                    {QStringLiteral("document")})),
        tool(QStringLiteral("search_documents"),
             QStringLiteral("Searches the open documents (or one) for a regular expression; gives document, line number and line."),
             schema({{QStringLiteral("pattern"), stringProperty(QStringLiteral("A regular expression (Perl syntax)"))},
                     {QStringLiteral("document"), stringProperty(QStringLiteral("Only this document (optional)"))},
                     {QStringLiteral("case_sensitive"), QJsonObject{{QStringLiteral("type"), QStringLiteral("boolean")}}}},
                    {QStringLiteral("pattern")})),
        tool(QStringLiteral("edit_document"),
             QStringLiteral("Proposes a change: replaces old_string by new_string in a document. old_string must be exactly once "
                            "in it (give enough lines around it) unless replace_all is true. The change is NOT applied: w+ shows "
                            "it to the user as a comparison, who takes it over, edits it or discards it. Several edits of one "
                            "document collect in the same proposal."),
             schema({{QStringLiteral("document"), document},
                     {QStringLiteral("old_string"), stringProperty(QStringLiteral("The exact text to replace"))},
                     {QStringLiteral("new_string"), stringProperty(QStringLiteral("Its replacement"))},
                     {QStringLiteral("replace_all"), QJsonObject{{QStringLiteral("type"), QStringLiteral("boolean")}}}},
                    {QStringLiteral("document"), QStringLiteral("old_string"), QStringLiteral("new_string")})),
        tool(QStringLiteral("write_document"),
             QStringLiteral("Proposes a whole new text for a document (prefer edit_document for parts), or the text of a "
                            "new file: a path that does not exist yet, in an existing folder (relative paths are in the "
                            "project folder). Like edit_document it is only shown to the user as a comparison; a new file is "
                            "created only when the user takes the text over and saves it."),
             schema({{QStringLiteral("document"), document}, {QStringLiteral("content"), stringProperty(QStringLiteral("The whole new text"))}},
                    {QStringLiteral("document"), QStringLiteral("content")})),
        tool(QStringLiteral("document_outline"),
             QStringLiteral("Gives the outline of an open document as w+'s Outline panel shows it, with line numbers: keys and "
                            "elements (JSON, YAML, XML, HTML), sections (INI, TOML), headings (Markdown), or the classes, methods "
                            "and functions of program code. Use it to find your way in long documents, then read parts with "
                            "read_document."),
             schema({{QStringLiteral("document"), document},
                     {QStringLiteral("max_entries"), integerProperty(QStringLiteral("At most this many entries (default 500)"))}},
                    {QStringLiteral("document")})),
        tool(QStringLiteral("query_document"),
             QStringLiteral("Runs a JSONPath query (JSON, YAML, INI, TOML; e.g. \"$.users[*].name\", \"$..id\") or an XPath "
                            "query (XML, HTML; e.g. \"//item/@id\") on an open document's structure. Gives each match's line, "
                            "path and value (shortened). Faster and more exact than reading big data files."),
             schema({{QStringLiteral("document"), document}, {QStringLiteral("path"), stringProperty(QStringLiteral("The JSONPath or XPath"))}},
                    {QStringLiteral("document"), QStringLiteral("path")})),
        tool(QStringLiteral("git_status"),
             QStringLiteral("git status of the repository the project folder (or path) is in: the branch, staged, changed and "
                            "untracked files. Read-only, like all git tools."),
             schema({{QStringLiteral("path"), stringProperty(QStringLiteral("A file or folder in the repository (optional)"))}}, {})),
        tool(QStringLiteral("git_diff"),
             QStringLiteral("Changes as a unified diff: the working tree against the index (default), the staged changes "
                            "(staged: true), or against a revision (\"HEAD\", a branch, a commit). Compares the files on disk: "
                            "unsaved changes in w+ are not in it (read_document has them)."),
             schema({{QStringLiteral("path"), stringProperty(QStringLiteral("Only this file or folder (optional)"))},
                     {QStringLiteral("revision"), stringProperty(QStringLiteral("Compare with this revision (optional)"))},
                     {QStringLiteral("staged"), QJsonObject{{QStringLiteral("type"), QStringLiteral("boolean")}}}},
                    {})),
        tool(QStringLiteral("git_log"),
             QStringLiteral("Commits, newest first: short hash, date, author, subject; of a file or folder with path."),
             schema({{QStringLiteral("path"), stringProperty(QStringLiteral("Only commits that changed this file or folder (optional)"))},
                     {QStringLiteral("revision"), stringProperty(QStringLiteral("Start here instead of HEAD, or a range \"main..HEAD\" (optional)"))},
                     {QStringLiteral("max_count"), integerProperty(QStringLiteral("Number of commits (default 20, at most 100)"))}},
                    {})),
        tool(QStringLiteral("git_show"),
             QStringLiteral("A commit with its message and changes; with path, that file's content at the revision instead."),
             schema({{QStringLiteral("revision"), stringProperty(QStringLiteral("A commit, branch or tag"))},
                     {QStringLiteral("path"), stringProperty(QStringLiteral("A file (optional)"))}},
                    {QStringLiteral("revision")})),
        tool(QStringLiteral("git_blame"),
             QStringLiteral("For each line of a file the commit, author and date that last changed it. For an open document "
                            "with unsaved changes, the editor's text is used (changed lines show as not committed). Use "
                            "offset and limit for parts."),
             schema({{QStringLiteral("path"), stringProperty(QStringLiteral("The file"))},
                     {QStringLiteral("offset"), integerProperty(QStringLiteral("First line (1-based)"))},
                     {QStringLiteral("limit"), integerProperty(QStringLiteral("Number of lines (default 200)"))}},
                    {QStringLiteral("path")})),
        tool(QStringLiteral("list_api_requests"),
             QStringLiteral("Lists the requests the user set up in w+'s API menu (REST APIs of the project): path, method, URL, "
                            "headers, body and parameters, with {parameters} and {{variables}} not filled in, and the active "
                            "environment."),
             schema({}, {})),
        tool(QStringLiteral("send_api_request"),
             QStringLiteral("Sends a request of w+'s API menu with its authentication and the active environment's variables, "
                            "and gives the answer (status, headers, body). The user is asked first: GET/HEAD once per chat, "
                            "anything else every time; a declined request is not sent. Use it to look at real data or try an "
                            "endpoint, not to change data unless the user asked for it."),
             schema({{QStringLiteral("request"), stringProperty(QStringLiteral("The request's id or path (\"Group / Name\") from list_api_requests"))},
                     {QStringLiteral("values"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                                                            {QStringLiteral("description"), QStringLiteral("Its parameters' values by name")},
                                                            {QStringLiteral("additionalProperties"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}}}},
                    {QStringLiteral("request")})),
    };
}

QStringList ToolBox::builtInNames()
{
    QStringList names;
    for (const QJsonValue &value : definitions())
        names << value.toObject().value(QStringLiteral("name")).toString();
    return names;
}

QJsonArray ToolBox::allDefinitions() const
{
    QJsonArray all = definitions();
    for (const UserTool &user : m_userTools)
        all.append(tool(user.name, user.description, user.inputSchema));
    return all;
}

QJsonArray ToolBox::mcpDefinitions(const QJsonArray &definitions)
{
    QJsonArray tools;
    for (const QJsonValue &value : definitions) {
        QJsonObject tool = value.toObject();
        tool.insert(QStringLiteral("inputSchema"), tool.take(QStringLiteral("input_schema")));
        tools.append(tool);
    }
    return tools;
}

QString ToolBox::instructions()
{
    return QStringLiteral(
        "\n# Working with w+'s documents\n\n"
        "You have tools for the documents open in w+: list_documents, read_document, search_documents, edit_document, "
        "write_document. Open documents may have unsaved changes, so read them with read_document, not from disk. "
        "Change files only with edit_document or write_document: every change becomes a proposal the user sees as a "
        "comparison in w+ and takes over, edits or discards; never claim a change was applied. Change other files the "
        "task needs (an included function, a caller) the same way; write_document with a new path proposes a new file. After a proposal, read_document gives its working "
        "copy, so later edits build on it. Notes from w+ at the start of a message tell you what the user did with "
        "your proposals.\n"
        "For long or structured documents use document_outline (keys, sections, headings, functions with their lines) "
        "and query_document (JSONPath/XPath) before reading parts. The git tools (git_status, git_diff, git_log, "
        "git_show, git_blame) only read the repository; never suggest that you committed or changed anything in it.\n"
        "list_api_requests shows the REST requests the user set up in w+'s API menu; send_api_request sends one after the "
        "user allowed it (secret values come back as {{placeholders}}). Further tools may be the user's own (HTTP requests "
        "or w+ commands); they also ask the user before anything is sent or run.\n");
}

ToolBox::ToolBox(ToolHost &host)
    : m_host(host)
    , m_git(std::make_unique<GitRunner>())
{
}

ToolBox::~ToolBox()
{
    *m_alive = false;
}

bool ToolBox::answersLater(const QString &name)
{
    return name.startsWith(QLatin1String("git_")) || name == QLatin1String("document_outline") || name == QLatin1String("query_document")
           || name == QLatin1String("send_api_request");
}

void ToolBox::start(const QString &name, const QJsonObject &input, ToolDone done)
{
    const auto user = std::find_if(m_userTools.begin(), m_userTools.end(), [&name](const UserTool &t) { return t.name == name; });
    if (!answersLater(name) && user == m_userTools.end()) {
        done(run(name, input));
        return;
    }
    // Never into a ToolBox (and its panel) that is gone.
    ToolDone guarded = [alive = std::weak_ptr<bool>(m_alive), done = std::move(done)](const ToolResult &result) {
        if (alive.lock())
            done(result);
    };
    if (user != m_userTools.end())
        runUserTool(*user, input, std::move(guarded));
    else if (name == QLatin1String("send_api_request"))
        sendApiRequest(input, std::move(guarded));
    else if (name == QLatin1String("document_outline"))
        structure(input, false, std::move(guarded));
    else if (name == QLatin1String("query_document"))
        structure(input, true, std::move(guarded));
    else
        runGit(name, input, std::move(guarded));
}

int ToolBox::takeProposalCount()
{
    const int count = m_proposals;
    m_proposals = 0;
    return count;
}

void ToolBox::reset()
{
    m_tracked.clear();
    m_proposals = 0;
    m_readsAllowed = false;
}

namespace {

// An argument of the model as the text a {placeholder} gets.
QString valueText(const QJsonValue &value)
{
    switch (value.type()) {
    case QJsonValue::String: return value.toString();
    case QJsonValue::Bool: return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    case QJsonValue::Double: {
        const double number = value.toDouble();
        return number == double(qint64(number)) ? QString::number(qint64(number)) : QString::number(number, 'g', 15);
    }
    case QJsonValue::Array: return QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact));
    case QJsonValue::Object: return QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact));
    default: return {};
    }
}

QMap<QString, QString> valuesOf(const QJsonObject &object)
{
    QMap<QString, QString> values;
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!it.value().isNull() && !it.value().isUndefined())
            values.insert(it.key(), valueText(it.value()));
    return values;
}

// The request as the user sees it before deciding.
QString shownRequest(const QString &method, const QString &url, const QStringList &headers, const QString &body,
                     const QMap<QString, QString> &values)
{
    QString text = method + QLatin1Char(' ') + url;
    if (!values.isEmpty()) {
        QStringList pairs;
        for (auto it = values.cbegin(); it != values.cend(); ++it)
            pairs << it.key() + QLatin1Char('=') + it.value();
        text += QStringLiteral("\nValues: ") + pairs.join(QStringLiteral(", "));
    }
    if (!headers.isEmpty())
        text += QLatin1Char('\n') + headers.join(QLatin1Char('\n'));
    if (!body.isEmpty())
        text += QStringLiteral("\n\n") + body.left(4000);
    return text;
}

ToolResult answerResult(const ApiAnswer &answer)
{
    if (!answer.sent || answer.status == 0)
        return {answer.error.isEmpty() ? QStringLiteral("No answer.") : answer.error, true};
    QString text = QStringLiteral("HTTP %1 %2 (%3 ms)\n%4 %5\n").arg(answer.status).arg(answer.reason).arg(answer.elapsedMs)
                       .arg(answer.method, answer.url);
    text += answer.headers.join(QLatin1Char('\n')) + QStringLiteral("\n\n");
    if (answer.binary) {
        text += QStringLiteral("(a binary answer of %1 bytes)").arg(answer.body.size());
    } else {
        QString body = QString::fromUtf8(answer.body);
        if (body.size() > GitRunner::kMaxOutput)
            body = body.left(GitRunner::kMaxOutput) + QStringLiteral("\n... (cut: %1 characters in all)").arg(body.size());
        text += body;
    }
    return {text, false};
}

} // namespace

ToolResult ToolBox::listApiRequests()
{
    const std::vector<ApiRequestItem> requests = m_host.apiRequests();
    if (requests.empty())
        return {QStringLiteral("The API menu has no requests.")};
    const QString environment = m_host.apiEnvironment();
    QString text = QStringLiteral("Requests of w+'s API menu (active environment: %1):\n")
                       .arg(environment.isEmpty() ? QStringLiteral("none") : environment);
    for (const ApiRequestItem &r : requests) {
        text += QStringLiteral("\n- %1 (id %2)\n  %3 %4\n").arg(r.path, r.id, r.method, r.url);
        for (const QString &parameter : r.parameters)
            text += QStringLiteral("  parameter: %1\n").arg(parameter);
        for (const QString &header : r.headers)
            text += QStringLiteral("  header: %1\n").arg(header);
        if (!r.body.isEmpty())
            text += QStringLiteral("  body:\n    %1\n").arg(r.body.left(2000).replace(QLatin1Char('\n'), QStringLiteral("\n    ")));
    }
    return {text};
}

const ApiRequestItem *ToolBox::findApiRequest(const std::vector<ApiRequestItem> &requests, const QString &wanted) const
{
    const QString name = wanted.trimmed();
    for (const ApiRequestItem &r : requests)
        if (r.id == name)
            return &r;
    const auto normalized = [](const QString &path) {
        QStringList parts;
        for (const QString &part : path.split(QLatin1Char('/')))
            parts << part.trimmed();
        return parts.join(QLatin1Char('/'));
    };
    for (const ApiRequestItem &r : requests)
        if (normalized(r.path).compare(normalized(name), Qt::CaseInsensitive) == 0)
            return &r;
    return nullptr;
}

void ToolBox::sendApiRequest(const QJsonObject &input, ToolDone done)
{
    const std::vector<ApiRequestItem> requests = m_host.apiRequests();
    const QString wanted = input.value(QStringLiteral("request")).toString();
    const ApiRequestItem *request = findApiRequest(requests, wanted);
    if (!request) {
        done({QStringLiteral("There is no request \"%1\" in the API menu (list_api_requests lists them).").arg(wanted), true});
        return;
    }
    ApiSend send;
    send.requestId = request->id;
    send.values = valuesOf(input.value(QStringLiteral("values")).toObject());
    sendAfterConsent(send, request->method,
                     request->path + QStringLiteral("\n\n") + shownRequest(request->method, request->url, {}, {}, send.values),
                     std::nullopt, std::move(done));
}

void ToolBox::sendAfterConsent(const ApiSend &request, const QString &method, const QString &shown, std::optional<bool> confirm,
                               ToolDone done)
{
    const bool reading = method == QLatin1String("GET") || method == QLatin1String("HEAD");
    const std::weak_ptr<bool> alive = m_alive;
    const auto send = [this, alive, request](ToolDone finished) {
        if (!alive.lock())
            return;
        m_host.sendApi(request, [finished = std::move(finished)](const ApiAnswer &answer) { finished(answerResult(answer)); });
    };
    if ((confirm.has_value() && !*confirm) || (!confirm.has_value() && reading && m_readsAllowed)) {
        send(std::move(done));
        return;
    }
    const bool everyTime = confirm.value_or(!reading);
    const QString question = everyTime ? QStringLiteral("The assistant wants to send this request. Send it?")
                                       : QStringLiteral("The assistant wants to send GET requests through the API menu. Allow them "
                                                        "for this chat? (Other methods are asked every time.) The first one:");
    m_host.confirm(QStringLiteral("Assistant: API request"), question, shown,
                   [this, alive, everyTime, send, done = std::move(done)](bool yes) mutable {
                       if (!alive.lock())
                           return;
                       if (!yes) {
                           done({QStringLiteral("The user declined; the request was not sent. Do not send it again unless asked."), true});
                           return;
                       }
                       if (!everyTime)
                           m_readsAllowed = true;
                       send(std::move(done));
                   });
}

void ToolBox::runUserTool(const UserTool &tool, const QJsonObject &input, ToolDone done)
{
    const QMap<QString, QString> values = valuesOf(input);
    switch (tool.kind) {
    case UserTool::Kind::Command: {
        const QString command = tool.command;
        const auto run = [this, command](ToolDone finished) {
            if (m_host.runCommand(command))
                finished({QStringLiteral("Ran the command %1 (on the document in front).").arg(command)});
            else
                finished({QStringLiteral("The command %1 does not exist or is disabled now.").arg(command), true});
        };
        if (tool.confirm.has_value() && !*tool.confirm) {
            run(std::move(done));
            return;
        }
        m_host.confirm(QStringLiteral("Assistant: %1").arg(tool.name),
                       QStringLiteral("The assistant wants to run the w+ command \"%1\" (your tool %2). Run it?").arg(command, tool.name),
                       tool.description,
                       [alive = std::weak_ptr<bool>(m_alive), run, done = std::move(done)](bool yes) mutable {
                           if (!alive.lock())
                               return;
                           if (yes)
                               run(std::move(done));
                           else
                               done({QStringLiteral("The user declined; the command was not run."), true});
                       });
        return;
    }
    case UserTool::Kind::Api: {
        const std::vector<ApiRequestItem> requests = m_host.apiRequests();
        const ApiRequestItem *request = findApiRequest(requests, tool.api);
        if (!request) {
            done({QStringLiteral("The tool's request \"%1\" is not in the API menu.").arg(tool.api), true});
            return;
        }
        ApiSend send;
        send.requestId = request->id;
        send.values = values;
        sendAfterConsent(send, request->method,
                         tool.name + QStringLiteral(": ") + request->path + QStringLiteral("\n\n")
                             + shownRequest(request->method, request->url, {}, {}, values),
                         tool.confirm, std::move(done));
        return;
    }
    case UserTool::Kind::Request: {
        ApiSend send;
        send.values = values;
        send.method = tool.method;
        send.url = tool.url;
        send.headers = tool.headers;
        send.body = tool.body;
        send.contentType = tool.contentType;
        sendAfterConsent(send, tool.method,
                         tool.name + QStringLiteral("\n\n") + shownRequest(tool.method, tool.url, tool.headers, tool.body, values),
                         tool.confirm, std::move(done));
        return;
    }
    }
}

ToolBox::Resolved ToolBox::resolve(const QString &document)
{
    Resolved resolved;
    const std::vector<DocumentInfo> documents = m_host.documents();
    const QString wanted = document.trimmed();
    const QString absolute = wanted.isEmpty() ? QString()
                             : QFileInfo(wanted).isAbsolute() || m_folder.isEmpty() ? QDir::cleanPath(wanted)
                                                                                    : QDir::cleanPath(QDir(m_folder).absoluteFilePath(wanted));
    const auto labelOf = [this](const QString &path) {
        if (!m_folder.isEmpty()) {
            const QString relative = QDir(m_folder).relativeFilePath(path);
            if (!relative.startsWith(QLatin1String("..")))
                return relative;
        }
        return QDir::toNativeSeparators(path);
    };
    for (const DocumentInfo &d : documents) {
        const bool match = wanted.isEmpty() ? d.active
                                            : (!d.filePath.isEmpty() && !absolute.isEmpty() && samePath(d.filePath, absolute))
                                                  || d.name == wanted;
        if (match) {
            resolved.key = d.filePath.isEmpty() ? d.name : d.filePath;
            resolved.label = d.filePath.isEmpty() ? d.name : labelOf(d.filePath);
            resolved.open = true;
            resolved.exists = true;
            return resolved;
        }
    }
    if (!absolute.isEmpty() && QFileInfo(absolute).isFile()) {
        resolved.key = absolute;
        resolved.label = labelOf(absolute);
        resolved.exists = true;
    } else if (!absolute.isEmpty() && QFileInfo(absolute).isAbsolute()) {
        resolved.key = absolute; // a file that may be created (write_document)
        resolved.label = labelOf(absolute);
    } else {
        resolved.label = wanted.isEmpty() ? QStringLiteral("(no document in front)") : wanted;
    }
    return resolved;
}

std::optional<QString> ToolBox::current(const Resolved &doc, QString *source)
{
    if (doc.open) {
        if (std::optional<QString> proposal = m_host.proposal(doc.key)) {
            *source = QStringLiteral("the open proposal (the working copy, with the user's edits)");
            return normalized(*proposal);
        }
        if (std::optional<QString> text = m_host.text(doc.key)) {
            *source = QStringLiteral("the editor");
            return normalized(*text);
        }
        return std::nullopt;
    }
    if (!doc.exists)
        return std::nullopt;
    QFile file(doc.key);
    if (file.size() > kDiskLimit || !file.open(QIODevice::ReadOnly))
        return std::nullopt;
    *source = QStringLiteral("the file on disk");
    return normalized(QString::fromUtf8(file.readAll()));
}

ToolResult ToolBox::run(const QString &name, const QJsonObject &input)
{
    if (answersLater(name))
        return {QStringLiteral("%1 answers later: run it with start().").arg(name), true};
    if (name == QLatin1String("list_documents"))
        return listDocuments();
    if (name == QLatin1String("read_document"))
        return readDocument(input);
    if (name == QLatin1String("search_documents"))
        return searchDocuments(input);
    if (name == QLatin1String("edit_document"))
        return editDocument(input);
    if (name == QLatin1String("list_api_requests"))
        return listApiRequests();
    if (name == QLatin1String("write_document"))
        return writeDocument(input);
    return {QStringLiteral("Unknown tool: %1").arg(name), true};
}

ToolResult ToolBox::listDocuments()
{
    const std::vector<DocumentInfo> documents = m_host.documents();
    if (documents.empty())
        return {QStringLiteral("No documents are open.")};
    QStringList lines;
    if (!m_folder.isEmpty())
        lines << QStringLiteral("Project folder: %1").arg(QDir::toNativeSeparators(m_folder));
    for (const DocumentInfo &d : documents) {
        QStringList marks;
        if (d.active)
            marks << QStringLiteral("in front");
        if (d.modified)
            marks << QStringLiteral("unsaved changes");
        if (d.proposal)
            marks << QStringLiteral("proposal open");
        if (!d.formatId.isEmpty())
            marks << d.formatId;
        lines << QStringLiteral("- %1%2").arg(d.filePath.isEmpty() ? d.name + QStringLiteral(" (not saved yet)") : QDir::toNativeSeparators(d.filePath),
                                             marks.isEmpty() ? QString() : QStringLiteral(" [%1]").arg(marks.join(QStringLiteral(", "))));
    }
    return {lines.join(QLatin1Char('\n'))};
}

ToolResult ToolBox::readDocument(const QJsonObject &input)
{
    const Resolved doc = resolve(input.value(QStringLiteral("document")).toString());
    QString source;
    const std::optional<QString> text = current(doc, &source);
    if (!text)
        return {QStringLiteral("%1 is not open and no readable file (up to 2 MB).").arg(doc.label), true};
    const QStringList lines = text->split(QLatin1Char('\n'));
    const int total = text->endsWith(QLatin1Char('\n')) ? int(lines.size()) - 1 : int(lines.size());
    const int offset = std::max(1, input.value(QStringLiteral("offset")).toInt(1));
    const int limit = std::clamp(input.value(QStringLiteral("limit")).toInt(kReadLimit), 1, kReadLimit);
    QString out = QStringLiteral("%1 (%2, %3 lines):\n").arg(doc.label, source).arg(total);
    const int last = std::min(total, offset + limit - 1);
    for (int i = offset; i <= last; ++i) {
        QString line = lines.at(i - 1);
        if (line.size() > 2000)
            line = line.left(2000) + QStringLiteral(" [... line shortened]");
        out += QStringLiteral("%1\t%2\n").arg(i, 6).arg(line);
    }
    if (last < total)
        out += QStringLiteral("[... %1 more lines: read on with offset %2]\n").arg(total - last).arg(last + 1);
    return {out};
}

ToolResult ToolBox::searchDocuments(const QJsonObject &input)
{
    QRegularExpression::PatternOptions options = QRegularExpression::UseUnicodePropertiesOption;
    if (!input.value(QStringLiteral("case_sensitive")).toBool(false))
        options |= QRegularExpression::CaseInsensitiveOption;
    const QRegularExpression pattern(input.value(QStringLiteral("pattern")).toString(), options);
    if (!pattern.isValid() || pattern.pattern().isEmpty())
        return {QStringLiteral("Not a valid regular expression: %1").arg(pattern.errorString()), true};
    std::vector<Resolved> targets;
    if (const QString only = input.value(QStringLiteral("document")).toString(); !only.isEmpty()) {
        targets.push_back(resolve(only));
    } else {
        for (const DocumentInfo &d : m_host.documents())
            targets.push_back(resolve(d.filePath.isEmpty() ? d.name : d.filePath));
    }
    QStringList matches;
    int count = 0;
    for (const Resolved &doc : targets) {
        QString source;
        const std::optional<QString> text = current(doc, &source);
        if (!text)
            continue;
        const QStringList lines = text->split(QLatin1Char('\n'));
        for (int i = 0; i < lines.size(); ++i) {
            if (!pattern.match(lines.at(i)).hasMatch())
                continue;
            if (++count <= 100)
                matches << QStringLiteral("%1:%2: %3").arg(doc.label).arg(i + 1).arg(lines.at(i).left(300));
        }
    }
    if (matches.isEmpty())
        return {QStringLiteral("No matches.")};
    if (count > 100)
        matches << QStringLiteral("[... %1 more matches]").arg(count - 100);
    return {matches.join(QLatin1Char('\n'))};
}

ToolResult ToolBox::editDocument(const QJsonObject &input)
{
    const Resolved doc = resolve(input.value(QStringLiteral("document")).toString());
    QString source;
    const std::optional<QString> text = current(doc, &source);
    if (!text)
        return {QStringLiteral("%1 is not open and no readable file.").arg(doc.label), true};
    const QString oldString = normalized(input.value(QStringLiteral("old_string")).toString());
    const QString newString = normalized(input.value(QStringLiteral("new_string")).toString());
    if (oldString.isEmpty())
        return {QStringLiteral("old_string is empty."), true};
    if (oldString == newString)
        return {QStringLiteral("old_string and new_string are the same."), true};
    const qsizetype count = text->count(oldString);
    if (count == 0)
        return {QStringLiteral("old_string was not found in %1 (as in %2). Read it again with read_document.").arg(doc.label, source), true};
    const bool all = input.value(QStringLiteral("replace_all")).toBool(false);
    if (count > 1 && !all)
        return {QStringLiteral("old_string is %1 times in %2: give more lines around it, or replace_all.").arg(count).arg(doc.label), true};
    QString changed = *text;
    if (all)
        changed.replace(oldString, newString);
    else
        changed.replace(changed.indexOf(oldString), oldString.size(), newString);
    return proposeText(doc, changed, *text);
}

ToolResult ToolBox::writeDocument(const QJsonObject &input)
{
    const Resolved doc = resolve(input.value(QStringLiteral("document")).toString());
    const QString content = normalized(input.value(QStringLiteral("content")).toString());
    if (!doc.exists) {
        // A new file: proposed against an empty text in a new tab for its path.
        const QFileInfo file(doc.key);
        if (doc.key.isEmpty() || !file.isAbsolute())
            return {QStringLiteral("%1 is not open and no file: give an absolute path for a new file (there is no project "
                                   "folder for relative paths).")
                        .arg(doc.label),
                    true};
        if (file.exists())
            return {QStringLiteral("%1 is a folder or cannot be read.").arg(doc.label), true};
        if (!file.dir().exists())
            return {QStringLiteral("The folder of %1 does not exist: new files can only be proposed in existing folders.")
                        .arg(doc.label),
                    true};
        return proposeText(doc, content, QString());
    }
    QString source;
    const std::optional<QString> text = current(doc, &source);
    if (!text)
        return {QStringLiteral("%1 cannot be read.").arg(doc.label), true};
    return proposeText(doc, content, *text);
}

ToolResult ToolBox::proposeText(const Resolved &doc, const QString &text, const QString &before)
{
    // The document as the user has it, before anything is proposed for it.
    QString original = before;
    if (doc.open && !m_host.proposal(doc.key)) {
        if (const std::optional<QString> editor = m_host.text(doc.key))
            original = normalized(*editor);
    }
    if (!m_host.propose(doc.key, text, m_title))
        return {QStringLiteral("w+ could not show the proposal for %1.").arg(doc.label), true};
    // A file opened for the proposal is known by its path now.
    Tracked &tracked = m_tracked[doc.key];
    if (tracked.label.isEmpty()) {
        tracked.label = doc.label;
        tracked.original = original;
        tracked.newFile = !doc.exists;
    }
    tracked.proposed = text;
    ++m_proposals;
    if (!doc.exists)
        return {QStringLiteral("Proposed as a new file %1: the user sees it in w+ and decides; the file is created only when they "
                               "take it over and save it. Further edits of it build on this proposal.")
                    .arg(doc.label)};
    return {QStringLiteral("Proposed for %1: the user sees it as a comparison in w+ and decides; nothing is changed until they "
                           "take it over. Further edits of it build on this proposal.")
                .arg(doc.label)};
}

void ToolBox::structure(const QJsonObject &input, bool query, ToolDone done)
{
    const Resolved doc = resolve(input.value(QStringLiteral("document")).toString());
    if (!doc.open) {
        done({QStringLiteral("%1 is not open in w+: the outline and structure queries need an open document. Read it with "
                             "read_document or search it with search_documents.")
                  .arg(doc.label),
              true});
        return;
    }
    const QString path = query ? input.value(QStringLiteral("path")).toString().trimmed() : QString();
    if (query && path.isEmpty()) {
        done({QStringLiteral("path is empty."), true});
        return;
    }
    const int max = query ? kQueryLimit : std::clamp(input.value(QStringLiteral("max_entries")).toInt(kOutlineLimit), 1, 5000);
    const QString label = doc.label;
    m_host.structure(doc.key, path, max, [done = std::move(done), label, path, query](const StructureResult &result) {
        if (!result.ok) {
            done({QStringLiteral("%1: %2").arg(label, result.error), true});
            return;
        }
        QStringList lines;
        const QString format = result.formatId.isEmpty() ? QString() : QStringLiteral(", %1").arg(result.formatId);
        if (query) {
            lines << QStringLiteral("%1%2: %3 match(es) of %4").arg(label, format).arg(result.items.size()).arg(path);
            for (const StructureItem &item : result.items)
                lines << QStringLiteral("line %1: %2 = %3").arg(item.line + 1).arg(item.label, item.detail);
            if (result.truncated)
                lines << QStringLiteral("[... more matches: make the path narrower]");
        } else {
            if (result.items.empty())
                return done({QStringLiteral("%1 has no outline (nothing named in it).").arg(label)});
            lines << QStringLiteral("Outline of %1%2 (line: entry):").arg(label, format);
            for (const StructureItem &item : result.items) {
                lines << QStringLiteral("%1: %2%3%4")
                             .arg(item.line + 1, 6)
                             .arg(QString(item.depth * 2, QLatin1Char(' ')), item.label,
                                  item.detail.isEmpty() ? QString() : QLatin1Char(' ') + item.detail);
            }
            if (result.truncated)
                lines << QStringLiteral("[... more entries: ask for more with max_entries, or read parts]");
        }
        done({lines.join(QLatin1Char('\n'))});
    });
}

bool ToolBox::gitTarget(const QString &path, QString *folder, QString *file, QString *error)
{
    const QString wanted = path.trimmed();
    if (wanted.isEmpty()) {
        *folder = m_folder;
        if (folder->isEmpty()) {
            for (const DocumentInfo &d : m_host.documents()) {
                if (d.active && !d.filePath.isEmpty())
                    *folder = QFileInfo(d.filePath).absolutePath();
            }
        }
        if (folder->isEmpty()) {
            *error = QStringLiteral("No project folder: give a path in the repository.");
            return false;
        }
        return true;
    }
    const QString absolute = QFileInfo(wanted).isAbsolute() || m_folder.isEmpty() ? QDir::cleanPath(wanted)
                                                                                 : QDir::cleanPath(QDir(m_folder).absoluteFilePath(wanted));
    const QFileInfo info(absolute);
    if (info.isDir()) {
        *folder = absolute;
        return true;
    }
    // A file (it may be deleted already: its history is still there).
    if (!QFileInfo(info.absolutePath()).isDir()) {
        *error = QStringLiteral("%1: no such file or folder.").arg(wanted);
        return false;
    }
    *folder = info.absolutePath();
    *file = info.fileName();
    return true;
}

void ToolBox::runGit(const QString &name, const QJsonObject &input, ToolDone done)
{
    QString folder;
    QString file;
    QString error;
    const QString path = input.value(QStringLiteral("path")).toString();
    if (!gitTarget(path, &folder, &file, &error))
        return done({error, true});
    const QString revision = input.value(QStringLiteral("revision")).toString().trimmed();
    if (!revision.isEmpty() && !GitRunner::isSafeRevision(revision))
        return done({QStringLiteral("Not a revision: %1").arg(revision), true});
    const QStringList pathspec = file.isEmpty() ? (path.trimmed().isEmpty() ? QStringList() : QStringList{QStringLiteral(".")})
                                                : QStringList{file};
    QStringList arguments;
    QByteArray stdinText;
    if (name == QLatin1String("git_status")) {
        arguments << QStringLiteral("status") << QStringLiteral("--short") << QStringLiteral("--branch")
                  << QStringLiteral("--untracked-files=normal") << QStringLiteral("--") << pathspec;
    } else if (name == QLatin1String("git_diff")) {
        arguments << QStringLiteral("diff") << QStringLiteral("--no-ext-diff") << QStringLiteral("--no-textconv")
                  << QStringLiteral("--no-color");
        if (input.value(QStringLiteral("staged")).toBool(false))
            arguments << QStringLiteral("--cached");
        arguments << QStringLiteral("--end-of-options");
        if (!revision.isEmpty())
            arguments << revision;
        arguments << QStringLiteral("--") << pathspec;
    } else if (name == QLatin1String("git_log")) {
        const int count = std::clamp(input.value(QStringLiteral("max_count")).toInt(20), 1, kLogLimit);
        arguments << QStringLiteral("log") << QStringLiteral("--no-color") << QStringLiteral("--date=short")
                  << QStringLiteral("--format=%h %ad %an: %s") << QStringLiteral("-n") << QString::number(count)
                  << QStringLiteral("--end-of-options");
        if (!revision.isEmpty())
            arguments << revision;
        arguments << QStringLiteral("--") << pathspec;
    } else if (name == QLatin1String("git_show")) {
        if (revision.isEmpty())
            return done({QStringLiteral("revision is missing."), true});
        if (!file.isEmpty()) {
            arguments << QStringLiteral("show") << QStringLiteral("--no-textconv") << QStringLiteral("--end-of-options")
                      << QStringLiteral("%1:./%2").arg(revision, file);
        } else {
            arguments << QStringLiteral("show") << QStringLiteral("--no-ext-diff") << QStringLiteral("--no-textconv")
                      << QStringLiteral("--no-color") << QStringLiteral("--format=fuller") << QStringLiteral("--stat")
                      << QStringLiteral("--patch") << QStringLiteral("--end-of-options") << revision << QStringLiteral("--");
        }
    } else if (name == QLatin1String("git_blame")) {
        if (file.isEmpty())
            return done({QStringLiteral("git_blame needs a file."), true});
        const int offset = std::max(1, input.value(QStringLiteral("offset")).toInt(1));
        const int limit = std::clamp(input.value(QStringLiteral("limit")).toInt(200), 1, 2000);
        arguments << QStringLiteral("blame") << QStringLiteral("--date=short")
                  << QStringLiteral("-L") << QStringLiteral("%1,+%2").arg(offset).arg(limit);
        // An open document with unsaved changes: its text as the editor has it.
        const Resolved doc = resolve(QDir(folder).filePath(file));
        if (doc.open) {
            for (const DocumentInfo &d : m_host.documents()) {
                if (d.modified && !d.filePath.isEmpty() && samePath(d.filePath, doc.key)) {
                    if (const std::optional<QString> text = m_host.text(doc.key)) {
                        stdinText = text->toUtf8();
                        arguments << QStringLiteral("--contents") << QStringLiteral("-");
                    }
                }
            }
        }
        arguments << QStringLiteral("--") << file;
    } else {
        return done({QStringLiteral("Unknown tool: %1").arg(name), true});
    }
    m_git->run(folder, arguments, stdinText, std::move(done));
}

QString ToolBox::feedback()
{
    QStringList notes;
    for (auto it = m_tracked.begin(); it != m_tracked.end();) {
        Tracked &tracked = it.value();
        if (const std::optional<QString> working = m_host.proposal(it.key())) {
            const QString now = normalized(*working);
            if (now != tracked.proposed) {
                notes << QStringLiteral("The user edited your open proposal for %1 (still not taken over):\n%2")
                             .arg(tracked.label, lineDiff(tracked.proposed, now));
                tracked.proposed = now;
            }
            ++it;
            continue;
        }
        // Closed: taken over, discarded, or some of it.
        const QString now = normalized(m_host.text(it.key()).value_or(QString()));
        if (now == tracked.proposed)
            notes << (tracked.newFile ? QStringLiteral("The user took over your new file %1 (it is on disk once they save it).")
                                      : QStringLiteral("The user took over your proposal for %1."))
                         .arg(tracked.label);
        else if (now == tracked.original)
            notes << (tracked.newFile ? QStringLiteral("The user discarded your new file %1; it was not created.")
                                      : QStringLiteral("The user discarded your proposal for %1; it is unchanged."))
                         .arg(tracked.label);
        else
            notes << QStringLiteral("The user took over parts of your proposal for %1 (or changed it); the document differs from your "
                                    "proposal like this:\n%2")
                         .arg(tracked.label, lineDiff(tracked.proposed, now));
        it = m_tracked.erase(it);
    }
    return notes.join(QStringLiteral("\n\n"));
}

QString lineDiff(const QString &before, const QString &after, int maxLines)
{
    const QStringList a = before.split(QLatin1Char('\n'));
    const QStringList b = after.split(QLatin1Char('\n'));
    // The common start and end; the rest is compared line by line.
    qsizetype prefix = 0;
    while (prefix < a.size() && prefix < b.size() && a.at(prefix) == b.at(prefix))
        ++prefix;
    qsizetype suffix = 0;
    while (suffix < a.size() - prefix && suffix < b.size() - prefix && a.at(a.size() - 1 - suffix) == b.at(b.size() - 1 - suffix))
        ++suffix;
    const qsizetype n = a.size() - prefix - suffix;
    const qsizetype m = b.size() - prefix - suffix;
    if (n == 0 && m == 0)
        return {};
    if (n * m > 4'000'000)
        return QStringLiteral("(lines %1 to %2 changed: too much to show)").arg(prefix + 1).arg(prefix + std::max(n, m));
    // Longest common subsequence of the middle.
    std::vector<int> table(size_t((n + 1) * (m + 1)), 0);
    const auto at = [&](qsizetype i, qsizetype j) -> int & { return table[size_t(i * (m + 1) + j)]; };
    for (qsizetype i = n - 1; i >= 0; --i)
        for (qsizetype j = m - 1; j >= 0; --j)
            at(i, j) = a.at(prefix + i) == b.at(prefix + j) ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
    struct Op
    {
        QChar kind;
        QString line;
        qsizetype oldLine;
    };
    std::vector<Op> ops;
    for (qsizetype i = std::max<qsizetype>(0, prefix - 2); i < prefix; ++i)
        ops.push_back({QLatin1Char(' '), a.at(i), i + 1});
    qsizetype i = 0;
    qsizetype j = 0;
    while (i < n || j < m) {
        if (i < n && j < m && a.at(prefix + i) == b.at(prefix + j)) {
            ops.push_back({QLatin1Char(' '), a.at(prefix + i), prefix + i + 1});
            ++i;
            ++j;
        } else if (i < n && (j == m || at(i + 1, j) >= at(i, j + 1))) {
            ops.push_back({QLatin1Char('-'), a.at(prefix + i), prefix + i + 1}); // the old line first
            ++i;
        } else {
            ops.push_back({QLatin1Char('+'), b.at(prefix + j), prefix + i + 1});
            ++j;
        }
    }
    for (qsizetype k = 0; k < std::min<qsizetype>(2, suffix); ++k)
        ops.push_back({QLatin1Char(' '), a.at(a.size() - suffix + k), a.size() - suffix + k + 1});
    // Unchanged runs longer than four lines are cut down to two lines on each side.
    QStringList out;
    out << QStringLiteral("@@ line %1 @@").arg(ops.empty() ? 1 : ops.front().oldLine);
    for (size_t k = 0; k < ops.size(); ++k) {
        if (ops[k].kind == QLatin1Char(' ')) {
            size_t end = k;
            while (end < ops.size() && ops[end].kind == QLatin1Char(' '))
                ++end;
            if (end - k > 4 && k > 0 && end < ops.size()) {
                out << QLatin1Char(' ') + ops[k].line << QLatin1Char(' ') + ops[k + 1].line;
                out << QStringLiteral("@@ line %1 @@").arg(ops[end - 2].oldLine);
                out << QLatin1Char(' ') + ops[end - 2].line << QLatin1Char(' ') + ops[end - 1].line;
                k = end - 1;
                continue;
            }
        }
        out << ops[k].kind + ops[k].line;
    }
    if (out.size() > maxLines) {
        const qsizetype rest = out.size() - maxLines;
        out = out.mid(0, maxLines);
        out << QStringLiteral("[... %1 more lines]").arg(rest);
    }
    return out.join(QLatin1Char('\n'));
}

} // namespace assistant
