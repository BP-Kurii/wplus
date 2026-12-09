#include "Providers.h"

#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QStandardPaths>
#include <QJsonDocument>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <utility>

namespace assistant {

namespace {

constexpr auto kAnthropicVersion = "2026-10-21";
constexpr auto kFallbackBeta = "server-side-fallback-2026-07-01";

QString trimmedBase(QString url)
{
    url = url.trimmed();
    while (url.endsWith(QLatin1Char('/')))
        url.chop(1);
    // "https://api.openai.com/v1": the paths below add /v1 themselves.
    if (url.endsWith(QLatin1String("/v1")))
        url.chop(3);
    return url;
}

QNetworkRequest jsonRequest(const QString &url)
{
    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    // A streamed answer may pause while the model thinks; the timer restarts with every chunk.
    request.setTransferTimeout(180000);
    return request;
}

QJsonObject parseObject(const QByteArray &bytes)
{
    return QJsonDocument::fromJson(bytes).object();
}

QString systemOf(const ChatRequest &request)
{
    return request.tools.isEmpty() ? request.system : request.system + request.toolInstructions;
}

// A message as content blocks (its text as one block when it has none).
QJsonArray blocksOf(const ChatMessage &message)
{
    if (!message.anthropicContent.isEmpty())
        return message.anthropicContent;
    if (message.text.isEmpty())
        return {};
    return {QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), message.text}}};
}

QString typeOf(const QJsonValue &block)
{
    return block.toObject().value(QStringLiteral("type")).toString();
}

// The text blocks joined.
QString textOf(const QJsonArray &blocks)
{
    QString text;
    for (const QJsonValue &block : blocks)
        if (typeOf(block) == QLatin1String("text"))
            text += block.toObject().value(QStringLiteral("text")).toString();
    return text;
}

// A tool_result's content: a text, or text blocks.
QString resultText(const QJsonObject &block)
{
    const QJsonValue content = block.value(QStringLiteral("content"));
    return content.isArray() ? textOf(content.toArray()) : content.toString();
}

// The tools for OpenAI and Ollama: {"type": "function", "function": {name, description, parameters}}.
QJsonArray functionTools(const QJsonArray &tools)
{
    QJsonArray out;
    for (const QJsonValue &value : tools) {
        const QJsonObject tool = value.toObject();
        out.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("function")},
                               {QStringLiteral("function"), QJsonObject{{QStringLiteral("name"), tool.value(QStringLiteral("name"))},
                                                                        {QStringLiteral("description"), tool.value(QStringLiteral("description"))},
                                                                        {QStringLiteral("parameters"), tool.value(QStringLiteral("input_schema"))}}}});
    }
    return out;
}

// OpenAI's and Ollama's messages: tool calls on the assistant's message, each result a "tool"
// message (OpenAI: by the call's id; Ollama: by the tool's name, its arguments an object).
QJsonArray functionMessages(const ChatRequest &request, bool ollama)
{
    QJsonArray messages;
    if (const QString system = systemOf(request); !system.isEmpty())
        messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("system")}, {QStringLiteral("content"), system}});
    QHash<QString, QString> names; // a call's id -> its tool
    for (const ChatMessage &message : request.messages) {
        const QJsonArray blocks = blocksOf(message);
        const QString text = textOf(blocks);
        if (message.role == ChatMessage::Role::User) {
            for (const QJsonValue &value : blocks) {
                if (typeOf(value) != QLatin1String("tool_result"))
                    continue;
                const QJsonObject block = value.toObject();
                const QString id = block.value(QStringLiteral("tool_use_id")).toString();
                QJsonObject result{{QStringLiteral("role"), QStringLiteral("tool")}, {QStringLiteral("content"), resultText(block)}};
                if (ollama)
                    result.insert(QStringLiteral("tool_name"), names.value(id));
                else
                    result.insert(QStringLiteral("tool_call_id"), id);
                messages.append(result);
            }
            if (!text.isEmpty())
                messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), text}});
            continue;
        }
        QJsonArray calls;
        for (const QJsonValue &value : blocks) {
            if (typeOf(value) != QLatin1String("tool_use"))
                continue;
            const QJsonObject block = value.toObject();
            const QString id = block.value(QStringLiteral("id")).toString();
            const QString name = block.value(QStringLiteral("name")).toString();
            const QJsonObject input = block.value(QStringLiteral("input")).toObject();
            names.insert(id, name);
            if (ollama)
                calls.append(QJsonObject{{QStringLiteral("function"), QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("arguments"), input}}}});
            else
                calls.append(QJsonObject{
                    {QStringLiteral("id"), id},
                    {QStringLiteral("type"), QStringLiteral("function")},
                    {QStringLiteral("function"),
                     QJsonObject{{QStringLiteral("name"), name},
                                 {QStringLiteral("arguments"), QString::fromUtf8(QJsonDocument(input).toJson(QJsonDocument::Compact))}}}});
        }
        if (text.isEmpty() && calls.isEmpty())
            continue;
        // OpenAI: no content (null) beside tool calls.
        const QJsonValue content = text.isEmpty() && !calls.isEmpty() && !ollama ? QJsonValue(QJsonValue::Null) : QJsonValue(text);
        QJsonObject entry{{QStringLiteral("role"), QStringLiteral("assistant")}, {QStringLiteral("content"), content}};
        if (!calls.isEmpty())
            entry.insert(QStringLiteral("tool_calls"), calls);
        messages.append(entry);
    }
    return messages;
}

// Gemini's contents: functionCall parts (with their thought signature) from the model,
// functionResponse parts from the user.
QJsonArray geminiContents(const ChatRequest &request)
{
    QJsonArray contents;
    QHash<QString, QString> names;
    for (const ChatMessage &message : request.messages) {
        const bool user = message.role == ChatMessage::Role::User;
        QJsonArray parts;
        for (const QJsonValue &value : blocksOf(message)) {
            const QJsonObject block = value.toObject();
            const QString type = typeOf(value);
            if (type == QLatin1String("text")) {
                if (const QString text = block.value(QStringLiteral("text")).toString(); !text.isEmpty())
                    parts.append(QJsonObject{{QStringLiteral("text"), text}});
            } else if (type == QLatin1String("tool_use") && !user) {
                const QString name = block.value(QStringLiteral("name")).toString();
                names.insert(block.value(QStringLiteral("id")).toString(), name);
                QJsonObject part{{QStringLiteral("functionCall"),
                                  QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("args"), block.value(QStringLiteral("input"))}}}};
                if (const QString signature = block.value(QStringLiteral("thought_signature")).toString(); !signature.isEmpty())
                    part.insert(QStringLiteral("thoughtSignature"), signature);
                parts.append(part);
            } else if (type == QLatin1String("tool_result") && user) {
                const bool error = block.value(QStringLiteral("is_error")).toBool();
                parts.append(QJsonObject{
                    {QStringLiteral("functionResponse"),
                     QJsonObject{{QStringLiteral("name"), names.value(block.value(QStringLiteral("tool_use_id")).toString())},
                                 {QStringLiteral("response"), QJsonObject{{error ? QStringLiteral("error") : QStringLiteral("result"), resultText(block)}}}}}});
            }
        }
        if (!parts.isEmpty())
            contents.append(QJsonObject{{QStringLiteral("role"), user ? QStringLiteral("user") : QStringLiteral("model")},
                                        {QStringLiteral("parts"), parts}});
    }
    return contents;
}

// Claude's blocks without what only other providers need (Gemini's signature).
QJsonArray anthropicBlocks(const QJsonArray &blocks)
{
    QJsonArray out;
    for (const QJsonValue &value : blocks) {
        QJsonObject block = value.toObject();
        block.remove(QStringLiteral("thought_signature"));
        out.append(block);
    }
    return out;
}

} // namespace

QString kindKey(ProviderKind kind)
{
    switch (kind) {
    case ProviderKind::Anthropic:
        return QStringLiteral("anthropic");
    case ProviderKind::OpenAI:
        return QStringLiteral("openai");
    case ProviderKind::Gemini:
        return QStringLiteral("gemini");
    case ProviderKind::Ollama:
        return QStringLiteral("ollama");
    case ProviderKind::ClaudeCode:
        return QStringLiteral("claudecode");
    case ProviderKind::OpenAICompatible:
        break;
    }
    return QStringLiteral("compatible");
}

ProviderKind kindOf(const QString &key)
{
    for (ProviderKind kind : {ProviderKind::Anthropic, ProviderKind::OpenAI, ProviderKind::Gemini, ProviderKind::Ollama,
                              ProviderKind::ClaudeCode})
        if (kindKey(kind) == key)
            return kind;
    return ProviderKind::OpenAICompatible;
}

bool Provider::isLocal() const
{
    if (kind == ProviderKind::ClaudeCode)
        return false; // a local program, but it talks to Anthropic
    const QString host = QUrl(baseUrl.trimmed()).host();
    if (host.isEmpty())
        return false;
    if (host == QLatin1String("localhost") || host.endsWith(QLatin1String(".local")) || host.endsWith(QLatin1String(".localhost")))
        return true;
    const QHostAddress address(host);
    if (address.isNull())
        return false;
    return address.isLoopback() || address.isPrivateUse() || address.isLinkLocal() || address.isSiteLocal()
           || address.isUniqueLocalUnicast();
}

QJsonObject Provider::toJson() const
{
    return {{QStringLiteral("id"), id},
            {QStringLiteral("kind"), kindKey(kind)},
            {QStringLiteral("name"), name},
            {QStringLiteral("baseUrl"), baseUrl},
            {QStringLiteral("enabled"), enabled},
            {QStringLiteral("models"), QJsonArray::fromStringList(models)}};
}

Provider Provider::fromJson(const QJsonObject &object)
{
    Provider provider;
    provider.id = object.value(QStringLiteral("id")).toString();
    provider.kind = kindOf(object.value(QStringLiteral("kind")).toString());
    provider.name = object.value(QStringLiteral("name")).toString();
    provider.baseUrl = object.value(QStringLiteral("baseUrl")).toString();
    provider.enabled = object.value(QStringLiteral("enabled")).toBool(true);
    for (const QJsonValue &model : object.value(QStringLiteral("models")).toArray())
        if (!model.toString().isEmpty())
            provider.models << model.toString();
    return provider;
}

std::vector<Provider> Provider::defaults()
{
    return {
        {QStringLiteral("anthropic"), ProviderKind::Anthropic, QStringLiteral("Claude"), QStringLiteral("https://api.anthropic.com"), false,
         {QStringLiteral("claude-opus-5-5"), QStringLiteral("claude-sonnet-5-5"), QStringLiteral("claude-haiku-5-5"),
          QStringLiteral("claude-fable-5-2")}},
        {QStringLiteral("claudecode"), ProviderKind::ClaudeCode, QStringLiteral("Claude Code"), QString(), false, ClaudeCode::models()},
        {QStringLiteral("openai"), ProviderKind::OpenAI, QStringLiteral("ChatGPT"), QStringLiteral("https://api.openai.com"), false, {}},
        {QStringLiteral("gemini"), ProviderKind::Gemini, QStringLiteral("Gemini"), QStringLiteral("https://generativelanguage.googleapis.com"),
         false, {}},
        {QStringLiteral("ollama"), ProviderKind::Ollama, QStringLiteral("Ollama"), QStringLiteral("http://localhost:11434"), false, {}},
    };
}

namespace Protocol {

bool usesServerFallback(const QString &model)
{
    static const QStringList models{QStringLiteral("claude-fable-5-2"), QStringLiteral("claude-fable-5-1"), QStringLiteral("claude-opus-5-5"),
                                    QStringLiteral("claude-opus-5"), QStringLiteral("claude-sonnet-5-5")};
    return models.contains(model);
}

HttpCall chat(const Provider &provider, const QString &key, const ChatRequest &request)
{
    HttpCall call;
    call.verb = "POST";
    const QString base = trimmedBase(provider.baseUrl);
    QJsonObject body;
    switch (provider.kind) {
    case ProviderKind::Anthropic: {
        call.request = jsonRequest(base + QStringLiteral("/v1/messages"));
        call.request.setRawHeader("x-api-key", key.toUtf8());
        call.request.setRawHeader("anthropic-version", kAnthropicVersion);
        body.insert(QStringLiteral("model"), request.model);
        body.insert(QStringLiteral("max_tokens"), request.maxTokens);
        body.insert(QStringLiteral("stream"), true);
        if (const QString system = systemOf(request); !system.isEmpty()) {
            // The system prompt (with CLAUDE.md) stays the same during a chat: cached.
            body.insert(QStringLiteral("system"),
                        QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                               {QStringLiteral("text"), system},
                                               {QStringLiteral("cache_control"), QJsonObject{{QStringLiteral("type"), QStringLiteral("ephemeral")}}}}});
        }
        QJsonArray messages;
        for (const ChatMessage &message : request.messages) {
            const bool user = message.role == ChatMessage::Role::User;
            QJsonObject entry{{QStringLiteral("role"), user ? QStringLiteral("user") : QStringLiteral("assistant")}};
            if (!message.anthropicContent.isEmpty())
                entry.insert(QStringLiteral("content"), anthropicBlocks(message.anthropicContent));
            else
                entry.insert(QStringLiteral("content"), message.text);
            messages.append(entry);
        }
        body.insert(QStringLiteral("messages"), messages);
        if (!request.effort.isEmpty())
            body.insert(QStringLiteral("output_config"), QJsonObject{{QStringLiteral("effort"), request.effort}});
        if (!request.tools.isEmpty()) {
            // Streamed: large inputs (a whole new document) come as they are written.
            QJsonArray tools;
            for (const QJsonValue &value : request.tools) {
                QJsonObject tool = value.toObject();
                tool.insert(QStringLiteral("eager_input_streaming"), true);
                tools.append(tool);
            }
            body.insert(QStringLiteral("tools"), tools);
        }
        if (usesServerFallback(request.model)) {
            call.request.setRawHeader("anthropic-beta", kFallbackBeta);
            body.insert(QStringLiteral("fallbacks"), QStringLiteral("default"));
        }
        break;
    }
    case ProviderKind::OpenAI:
    case ProviderKind::OpenAICompatible:
        call.request = jsonRequest(base + QStringLiteral("/v1/chat/completions"));
        if (!key.isEmpty())
            call.request.setRawHeader("Authorization", "Bearer " + key.toUtf8());
        body.insert(QStringLiteral("model"), request.model);
        body.insert(QStringLiteral("stream"), true);
        body.insert(QStringLiteral("messages"), functionMessages(request, false));
        if (!request.tools.isEmpty())
            body.insert(QStringLiteral("tools"), functionTools(request.tools));
        break;
    case ProviderKind::Gemini: {
        call.request = jsonRequest(base + QStringLiteral("/v1beta/models/%1:streamGenerateContent?alt=sse")
                                              .arg(QString::fromLatin1(QUrl::toPercentEncoding(request.model))));
        call.request.setRawHeader("x-goog-api-key", key.toUtf8());
        if (const QString system = systemOf(request); !system.isEmpty())
            body.insert(QStringLiteral("systemInstruction"),
                        QJsonObject{{QStringLiteral("parts"), QJsonArray{QJsonObject{{QStringLiteral("text"), system}}}}});
        body.insert(QStringLiteral("contents"), geminiContents(request));
        if (!request.tools.isEmpty()) {
            QJsonArray declarations;
            for (const QJsonValue &value : request.tools) {
                const QJsonObject tool = value.toObject();
                declarations.append(QJsonObject{{QStringLiteral("name"), tool.value(QStringLiteral("name"))},
                                                {QStringLiteral("description"), tool.value(QStringLiteral("description"))},
                                                {QStringLiteral("parametersJsonSchema"), tool.value(QStringLiteral("input_schema"))}});
            }
            body.insert(QStringLiteral("tools"), QJsonArray{QJsonObject{{QStringLiteral("functionDeclarations"), declarations}}});
        }
        break;
    }
    case ProviderKind::Ollama:
        call.request = jsonRequest(base + QStringLiteral("/api/chat"));
        body.insert(QStringLiteral("model"), request.model);
        body.insert(QStringLiteral("stream"), true);
        body.insert(QStringLiteral("messages"), functionMessages(request, true));
        if (!request.tools.isEmpty())
            body.insert(QStringLiteral("tools"), functionTools(request.tools));
        break;
    case ProviderKind::ClaudeCode:
        break; // a program, not a request (ClaudeCode::arguments)
    }
    call.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
    return call;
}

HttpCall models(const Provider &provider, const QString &key)
{
    HttpCall call;
    const QString base = trimmedBase(provider.baseUrl);
    switch (provider.kind) {
    case ProviderKind::Anthropic:
        call.request = jsonRequest(base + QStringLiteral("/v1/models?limit=1000"));
        call.request.setRawHeader("x-api-key", key.toUtf8());
        call.request.setRawHeader("anthropic-version", kAnthropicVersion);
        break;
    case ProviderKind::OpenAI:
    case ProviderKind::OpenAICompatible:
        call.request = jsonRequest(base + QStringLiteral("/v1/models"));
        if (!key.isEmpty())
            call.request.setRawHeader("Authorization", "Bearer " + key.toUtf8());
        break;
    case ProviderKind::Gemini:
        call.request = jsonRequest(base + QStringLiteral("/v1beta/models?pageSize=1000"));
        call.request.setRawHeader("x-goog-api-key", key.toUtf8());
        break;
    case ProviderKind::Ollama:
        call.request = jsonRequest(base + QStringLiteral("/api/tags"));
        break;
    case ProviderKind::ClaudeCode:
        break;
    }
    call.request.setTransferTimeout(30000);
    return call;
}

QStringList parseModels(ProviderKind kind, const QByteArray &json)
{
    const QJsonObject object = parseObject(json);
    QStringList ids;
    switch (kind) {
    case ProviderKind::Anthropic:
    case ProviderKind::OpenAICompatible:
        for (const QJsonValue &model : object.value(QStringLiteral("data")).toArray())
            ids << model.toObject().value(QStringLiteral("id")).toString();
        break;
    case ProviderKind::OpenAI: {
        // Only what chats: no embeddings, speech, images, moderation.
        static const QStringList chat{QStringLiteral("gpt-"), QStringLiteral("chatgpt-"), QStringLiteral("o1"), QStringLiteral("o3"),
                                      QStringLiteral("o4"), QStringLiteral("o5")};
        static const QStringList not_{QStringLiteral("embedding"), QStringLiteral("tts"), QStringLiteral("whisper"), QStringLiteral("dall-e"),
                                      QStringLiteral("image"), QStringLiteral("audio"), QStringLiteral("realtime"), QStringLiteral("moderation"),
                                      QStringLiteral("transcribe"), QStringLiteral("search"), QStringLiteral("instruct")};
        for (const QJsonValue &model : object.value(QStringLiteral("data")).toArray()) {
            const QString id = model.toObject().value(QStringLiteral("id")).toString();
            const bool isChat = std::any_of(chat.begin(), chat.end(), [&](const QString &p) { return id.startsWith(p); });
            const bool excluded = std::any_of(not_.begin(), not_.end(), [&](const QString &p) { return id.contains(p); });
            if (isChat && !excluded)
                ids << id;
        }
        std::sort(ids.begin(), ids.end(), std::greater<>());
        break;
    }
    case ProviderKind::Gemini:
        for (const QJsonValue &value : object.value(QStringLiteral("models")).toArray()) {
            const QJsonObject model = value.toObject();
            const QJsonArray methods = model.value(QStringLiteral("supportedGenerationMethods")).toArray();
            if (!methods.isEmpty() && !methods.contains(QStringLiteral("generateContent")))
                continue;
            QString id = model.value(QStringLiteral("name")).toString();
            if (id.startsWith(QLatin1String("models/")))
                id = id.mid(7);
            if (!id.contains(QLatin1String("embedding")))
                ids << id;
        }
        break;
    case ProviderKind::Ollama:
        for (const QJsonValue &model : object.value(QStringLiteral("models")).toArray())
            ids << model.toObject().value(QStringLiteral("name")).toString();
        break;
    case ProviderKind::ClaudeCode:
        ids = ClaudeCode::models();
        break;
    }
    ids.removeAll(QString());
    ids.removeDuplicates();
    return ids;
}

QString errorText(const QByteArray &body)
{
    const QJsonDocument document = QJsonDocument::fromJson(body);
    QJsonValue error = document.isArray() ? document.array().first().toObject().value(QStringLiteral("error"))
                                          : document.object().value(QStringLiteral("error"));
    if (error.isString())
        return error.toString();
    const QString message = error.toObject().value(QStringLiteral("message")).toString();
    if (!message.isEmpty())
        return message;
    return QString::fromUtf8(body.left(300)).trimmed();
}

} // namespace Protocol

namespace ClaudeCode {

QString program(const Provider &provider)
{
    if (!provider.baseUrl.trimmed().isEmpty())
        return provider.baseUrl.trimmed();
    QString found = QStandardPaths::findExecutable(QStringLiteral("claude"));
    if (found.isEmpty())
        found = QStandardPaths::findExecutable(QStringLiteral("claude"), {QDir::home().filePath(QStringLiteral(".local/bin"))});
    return found;
}

QStringList arguments(const ChatRequest &request)
{
    QStringList args{QStringLiteral("-p"),
                     QStringLiteral("--output-format"), QStringLiteral("stream-json"),
                     QStringLiteral("--verbose"),
                     QStringLiteral("--include-partial-messages"),
                     QStringLiteral("--tools"), request.readFiles ? QStringLiteral("Read,Glob,Grep") : QString(),
                     QStringLiteral("--strict-mcp-config"),
                     QStringLiteral("--permission-prompts"), QStringLiteral("none")};
    if (request.mcpConfig.isEmpty()) {
        // No MCP tool at all, not even the claude.ai connectors (Gmail, Drive, ...).
        args << QStringLiteral("--disallowedTools") << QStringLiteral("mcp__*");
    } else {
        // Only w+'s server (the connectors are off through ENABLE_CLAUDEAI_MCP_SERVERS), its
        // tools allowed without asking: they only read, or propose.
        args << QStringLiteral("--mcp-config") << request.mcpConfig << QStringLiteral("--allowedTools") << QStringLiteral("mcp__wplus,mcp__wplus_cli");
    }
    if (!request.model.isEmpty())
        args << QStringLiteral("--model") << request.model;
    if (!request.effort.isEmpty())
        args << QStringLiteral("--effort") << request.effort;
    if (!request.system.isEmpty())
        args << QStringLiteral("--append-system-prompt") << request.system;
    if (!request.sessionId.isEmpty())
        args << (request.resume ? QStringLiteral("--resume") : QStringLiteral("--session-id")) << request.sessionId;
    return args;
}

QStringList models()
{
    return {QStringLiteral("opus"), QStringLiteral("sonnet"), QStringLiteral("haiku"), QStringLiteral("fable")};
}

} // namespace ClaudeCode

QString activityText(const QString &name, const QJsonObject &input)
{
    QString shown = name;
    if (shown.startsWith(QLatin1String("mcp__wplus__")))
        shown = shown.mid(12);
    QString what;
    for (const char *key : {"document", "file_path", "pattern", "path", "command", "query", "url"}) {
        what = input.value(QString::fromLatin1(key)).toString();
        if (!what.isEmpty())
            break;
    }
    return what.isEmpty() ? shown : shown + QStringLiteral(": ") + what;
}

std::vector<ToolCall> StreamDecoder::toolCalls() const
{
    std::vector<ToolCall> calls;
    for (size_t i = 0; i < m_blocks.size(); ++i) {
        const QJsonObject &block = m_blocks[i];
        if (block.value(QStringLiteral("type")).toString() != QLatin1String("tool_use"))
            continue;
        calls.push_back({block.value(QStringLiteral("id")).toString(), block.value(QStringLiteral("name")).toString(),
                         block.value(QStringLiteral("input")).toObject(), m_invalidInput.contains(int(i))});
    }
    return calls;
}

std::vector<StreamEvent> StreamDecoder::feed(const QByteArray &bytes)
{
    std::vector<StreamEvent> events;
    m_buffer += bytes;
    qsizetype end;
    while ((end = m_buffer.indexOf('\n')) >= 0) {
        QByteArray text = m_buffer.left(end);
        m_buffer.remove(0, end + 1);
        if (text.endsWith('\r'))
            text.chop(1);
        line(text, events);
    }
    return events;
}

std::vector<StreamEvent> StreamDecoder::finish()
{
    std::vector<StreamEvent> events;
    if (!m_buffer.isEmpty()) {
        const QByteArray rest = m_buffer;
        m_buffer.clear();
        line(rest.trimmed(), events);
    }
    if (!m_done) {
        endOpenAiCalls(events);
        m_done = true;
        events.push_back({StreamEvent::Type::Done, {}, m_stopReason});
    }
    return events;
}

void StreamDecoder::addText(const QString &text)
{
    if (text.isEmpty())
        return;
    if (!m_blocks.empty() && m_blocks.back().value(QStringLiteral("type")).toString() == QLatin1String("text")) {
        QJsonObject &last = m_blocks.back();
        last.insert(QStringLiteral("text"), last.value(QStringLiteral("text")).toString() + text);
        return;
    }
    m_blocks.push_back(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), text}});
}

void StreamDecoder::addToolCall(QString id, const QString &name, const QJsonObject &input, bool invalid,
                                const QString &signature, std::vector<StreamEvent> &events)
{
    ++m_toolCalls;
    if (id.isEmpty())
        id = QStringLiteral("call_%1").arg(m_toolCalls); // Ollama and Gemini may give none
    QJsonObject block{{QStringLiteral("type"), QStringLiteral("tool_use")},
                      {QStringLiteral("id"), id},
                      {QStringLiteral("name"), name},
                      {QStringLiteral("input"), input}};
    if (!signature.isEmpty())
        block.insert(QStringLiteral("thought_signature"), signature);
    if (invalid)
        m_invalidInput.insert(int(m_blocks.size()));
    m_blocks.push_back(block);
    m_stopReason = QStringLiteral("tool_use");
    events.push_back({StreamEvent::Type::Activity, activityText(name, input), {}});
}

void StreamDecoder::endOpenAiCalls(std::vector<StreamEvent> &events)
{
    const QMap<int, QJsonObject> calls = std::exchange(m_openAiCalls, {});
    for (const QJsonObject &call : calls) {
        const QString arguments = call.value(QStringLiteral("arguments")).toString();
        QJsonParseError parseError;
        const QJsonDocument input = QJsonDocument::fromJson(arguments.toUtf8(), &parseError);
        const bool empty = arguments.trimmed().isEmpty();
        const bool valid = empty || (parseError.error == QJsonParseError::NoError && input.isObject());
        addToolCall(call.value(QStringLiteral("id")).toString(), call.value(QStringLiteral("name")).toString(),
                    valid && !empty ? input.object() : QJsonObject{}, !valid, {}, events);
    }
}

void StreamDecoder::openAi(const QJsonObject &object, std::vector<StreamEvent> &events)
{
    const QJsonObject choice = object.value(QStringLiteral("choices")).toArray().first().toObject();
    const QJsonObject delta = choice.value(QStringLiteral("delta")).toObject();
    if (!delta.value(QStringLiteral("reasoning_content")).toString().isEmpty())
        events.push_back({StreamEvent::Type::Thinking, {}, {}});
    const QString content = delta.value(QStringLiteral("content")).toString();
    if (!content.isEmpty()) {
        addText(content);
        events.push_back({StreamEvent::Type::Text, content, {}});
    }
    // Tool calls come in pieces: the first with id and name, then the arguments' text.
    for (const QJsonValue &value : delta.value(QStringLiteral("tool_calls")).toArray()) {
        const QJsonObject part = value.toObject();
        QJsonObject &call = m_openAiCalls[part.value(QStringLiteral("index")).toInt()];
        const QJsonObject function = part.value(QStringLiteral("function")).toObject();
        if (const QString id = part.value(QStringLiteral("id")).toString(); !id.isEmpty())
            call.insert(QStringLiteral("id"), id);
        if (const QString name = function.value(QStringLiteral("name")).toString(); !name.isEmpty())
            call.insert(QStringLiteral("name"), name);
        call.insert(QStringLiteral("arguments"),
                    call.value(QStringLiteral("arguments")).toString() + function.value(QStringLiteral("arguments")).toString());
    }
    if (const QString reason = choice.value(QStringLiteral("finish_reason")).toString(); !reason.isEmpty()) {
        m_stopReason = reason;
        endOpenAiCalls(events); // "tool_calls" (some servers say "stop"): tool_use
    }
}

void StreamDecoder::gemini(const QJsonObject &object, std::vector<StreamEvent> &events)
{
    const QJsonObject candidate = object.value(QStringLiteral("candidates")).toArray().first().toObject();
    for (const QJsonValue &value : candidate.value(QStringLiteral("content")).toObject().value(QStringLiteral("parts")).toArray()) {
        const QJsonObject part = value.toObject();
        if (part.contains(QStringLiteral("functionCall"))) {
            const QJsonObject call = part.value(QStringLiteral("functionCall")).toObject();
            addToolCall(call.value(QStringLiteral("id")).toString(), call.value(QStringLiteral("name")).toString(),
                        call.value(QStringLiteral("args")).toObject(), false, part.value(QStringLiteral("thoughtSignature")).toString(),
                        events);
        } else if (part.value(QStringLiteral("thought")).toBool()) {
            events.push_back({StreamEvent::Type::Thinking, {}, {}});
        } else if (const QString content = part.value(QStringLiteral("text")).toString(); !content.isEmpty()) {
            addText(content);
            events.push_back({StreamEvent::Type::Text, content, {}});
        }
    }
    if (const QString reason = candidate.value(QStringLiteral("finishReason")).toString(); !reason.isEmpty())
        m_stopReason = m_toolCalls > 0 ? QStringLiteral("tool_use") : reason; // "STOP" also after calls
}

void StreamDecoder::ollama(const QJsonObject &object, std::vector<StreamEvent> &events)
{
    const QJsonObject message = object.value(QStringLiteral("message")).toObject();
    if (!message.value(QStringLiteral("thinking")).toString().isEmpty())
        events.push_back({StreamEvent::Type::Thinking, {}, {}});
    if (const QString content = message.value(QStringLiteral("content")).toString(); !content.isEmpty()) {
        addText(content);
        events.push_back({StreamEvent::Type::Text, content, {}});
    }
    for (const QJsonValue &value : message.value(QStringLiteral("tool_calls")).toArray()) {
        const QJsonObject call = value.toObject();
        const QJsonObject function = call.value(QStringLiteral("function")).toObject();
        addToolCall(call.value(QStringLiteral("id")).toString(), function.value(QStringLiteral("name")).toString(),
                    function.value(QStringLiteral("arguments")).toObject(), false, {}, events);
    }
    if (object.value(QStringLiteral("done")).toBool()) {
        m_done = true;
        // "stop" also after tool calls.
        events.push_back({StreamEvent::Type::Done, {}, m_toolCalls > 0 ? QStringLiteral("tool_use")
                                                                        : object.value(QStringLiteral("done_reason")).toString(QStringLiteral("stop"))});
    }
}

QJsonArray StreamDecoder::anthropicContent() const
{
    QJsonArray content;
    for (const QJsonObject &block : m_blocks)
        if (!block.isEmpty())
            content.append(block);
    return content;
}

void StreamDecoder::line(const QByteArray &text, std::vector<StreamEvent> &events)
{
    if (m_done || text.isEmpty())
        return;
    QByteArray data = text;
    if (m_kind != ProviderKind::Ollama && m_kind != ProviderKind::ClaudeCode) {
        // Server-sent events: only the data lines matter (each holds one JSON object).
        if (!text.startsWith("data:"))
            return;
        data = text.mid(5).trimmed();
        if (data == "[DONE]") {
            endOpenAiCalls(events);
            m_done = true;
            events.push_back({StreamEvent::Type::Done, {}, m_stopReason});
            return;
        }
    }
    const QJsonObject object = parseObject(data);
    if (object.isEmpty())
        return;
    if (m_kind == ProviderKind::ClaudeCode) {
        claudeCode(object, events);
        return;
    }
    if (object.contains(QStringLiteral("error"))) {
        m_done = true;
        events.push_back({StreamEvent::Type::Error, Protocol::errorText(data), {}});
        return;
    }
    switch (m_kind) {
    case ProviderKind::Anthropic:
        anthropic(object, events);
        break;
    case ProviderKind::OpenAI:
    case ProviderKind::OpenAICompatible:
        openAi(object, events);
        break;
    case ProviderKind::Gemini:
        gemini(object, events);
        break;
    case ProviderKind::Ollama:
        ollama(object, events);
        break;
    case ProviderKind::ClaudeCode:
        break;
    }
}

void StreamDecoder::claudeCode(const QJsonObject &object, std::vector<StreamEvent> &events)
{
    if (const QString session = object.value(QStringLiteral("session_id")).toString(); !session.isEmpty())
        m_sessionId = session;
    // Messages of sub-agents are not the answer.
    if (!object.value(QStringLiteral("parent_tool_use_id")).isNull() && object.contains(QStringLiteral("parent_tool_use_id")))
        return;
    const QString type = object.value(QStringLiteral("type")).toString();
    const auto text = [&](const QString &part) {
        if (part.isEmpty())
            return;
        if (m_breakPending && m_textSeen)
            events.push_back({StreamEvent::Type::Text, QStringLiteral("\n\n"), {}});
        m_breakPending = false;
        m_textSeen = true;
        events.push_back({StreamEvent::Type::Text, part, {}});
    };
    if (type == QLatin1String("stream_event")) {
        const QJsonObject event = object.value(QStringLiteral("event")).toObject();
        const QString eventType = event.value(QStringLiteral("type")).toString();
        if (eventType == QLatin1String("message_start")) {
            m_breakPending = true;
            m_partialText = false;
        } else if (eventType == QLatin1String("content_block_start")) {
            if (event.value(QStringLiteral("content_block")).toObject().value(QStringLiteral("type")).toString() == QLatin1String("thinking"))
                events.push_back({StreamEvent::Type::Thinking, {}, {}});
        } else if (eventType == QLatin1String("content_block_delta")) {
            const QJsonObject delta = event.value(QStringLiteral("delta")).toObject();
            const QString deltaType = delta.value(QStringLiteral("type")).toString();
            if (deltaType == QLatin1String("text_delta")) {
                m_partialText = true;
                text(delta.value(QStringLiteral("text")).toString());
            } else if (deltaType == QLatin1String("thinking_delta")) {
                events.push_back({StreamEvent::Type::Thinking, {}, {}});
            }
        }
    } else if (type == QLatin1String("assistant")) {
        // The whole message: its tool calls (complete only here), its text when it did not
        // come in parts (an older Claude Code).
        for (const QJsonValue &value : object.value(QStringLiteral("message")).toObject().value(QStringLiteral("content")).toArray()) {
            const QJsonObject block = value.toObject();
            const QString blockType = block.value(QStringLiteral("type")).toString();
            if (blockType == QLatin1String("text") && !m_partialText) {
                text(block.value(QStringLiteral("text")).toString());
            } else if (blockType == QLatin1String("tool_use")) {
                events.push_back({StreamEvent::Type::Activity, activityText(block.value(QStringLiteral("name")).toString(),
                                                                            block.value(QStringLiteral("input")).toObject()), {}});
            }
        }
    } else if (type == QLatin1String("rate_limit_event")) {
        const QJsonObject info = object.value(QStringLiteral("rate_limit_info")).toObject();
        const QString window = info.value(QStringLiteral("rateLimitType")).toString();
        const QJsonObject windowInfo = info.value(QStringLiteral("unifiedWindows")).toObject().value(window).toObject();
        const QJsonValue used = windowInfo.value(QStringLiteral("utilization"));
        if (!window.isEmpty() && used.isDouble()) {
            StreamEvent event{StreamEvent::Type::Limit, window, {}};
            event.value = used.toDouble();
            events.push_back(event);
        }
    } else if (type == QLatin1String("result")) {
        m_done = true;
        const QString subtype = object.value(QStringLiteral("subtype")).toString();
        if (object.value(QStringLiteral("is_error")).toBool() || subtype.startsWith(QLatin1String("error"))) {
            QString message = object.value(QStringLiteral("result")).toString();
            if (message.isEmpty())
                message = subtype;
            events.push_back({StreamEvent::Type::Error, message, {}});
        } else {
            events.push_back({StreamEvent::Type::Done, {}, object.value(QStringLiteral("stop_reason")).toString(QStringLiteral("end_turn"))});
        }
    }
}

void StreamDecoder::anthropic(const QJsonObject &object, std::vector<StreamEvent> &events)
{
    const QString type = object.value(QStringLiteral("type")).toString();
    const int index = object.value(QStringLiteral("index")).toInt(-1);
    const auto block = [this](int at) -> QJsonObject & {
        if (at >= int(m_blocks.size()))
            m_blocks.resize(size_t(at) + 1);
        return m_blocks[size_t(at)];
    };
    if (type == QLatin1String("content_block_start") && index >= 0) {
        const QJsonObject start = object.value(QStringLiteral("content_block")).toObject();
        block(index) = start;
        if (start.value(QStringLiteral("type")).toString() == QLatin1String("thinking"))
            events.push_back({StreamEvent::Type::Thinking, {}, {}});
        else if (const QString text = start.value(QStringLiteral("text")).toString(); !text.isEmpty())
            events.push_back({StreamEvent::Type::Text, text, {}});
    } else if (type == QLatin1String("content_block_delta") && index >= 0) {
        const QJsonObject delta = object.value(QStringLiteral("delta")).toObject();
        const QString deltaType = delta.value(QStringLiteral("type")).toString();
        QJsonObject &target = block(index);
        const auto append = [&target](const QString &field, const QString &part) {
            target.insert(field, target.value(field).toString() + part);
        };
        if (deltaType == QLatin1String("text_delta")) {
            const QString text = delta.value(QStringLiteral("text")).toString();
            append(QStringLiteral("text"), text);
            events.push_back({StreamEvent::Type::Text, text, {}});
        } else if (deltaType == QLatin1String("thinking_delta")) {
            append(QStringLiteral("thinking"), delta.value(QStringLiteral("thinking")).toString());
            events.push_back({StreamEvent::Type::Thinking, {}, {}});
        } else if (deltaType == QLatin1String("signature_delta")) {
            append(QStringLiteral("signature"), delta.value(QStringLiteral("signature")).toString());
        } else if (deltaType == QLatin1String("input_json_delta")) {
            m_partialJson[index] += delta.value(QStringLiteral("partial_json")).toString();
        }
    } else if (type == QLatin1String("content_block_stop") && index >= 0 && index < int(m_blocks.size())) {
        QJsonObject &target = block(index);
        if (target.value(QStringLiteral("type")).toString() == QLatin1String("tool_use")) {
            const QString json = m_partialJson.take(index);
            QJsonParseError parseError;
            const QJsonDocument input = QJsonDocument::fromJson(json.toUtf8(), &parseError);
            if (json.trimmed().isEmpty()) {
                target.insert(QStringLiteral("input"), QJsonObject{});
            } else if (parseError.error == QJsonParseError::NoError && input.isObject()) {
                target.insert(QStringLiteral("input"), input.object());
            } else {
                target.insert(QStringLiteral("input"), QJsonObject{});
                m_invalidInput.insert(index);
            }
            events.push_back({StreamEvent::Type::Activity, activityText(target.value(QStringLiteral("name")).toString(),
                                                                        target.value(QStringLiteral("input")).toObject()), {}});
        }
    } else if (type == QLatin1String("message_delta")) {
        const QString reason = object.value(QStringLiteral("delta")).toObject().value(QStringLiteral("stop_reason")).toString();
        if (!reason.isEmpty())
            m_stopReason = reason;
    } else if (type == QLatin1String("message_stop")) {
        m_done = true;
        events.push_back({StreamEvent::Type::Done, {}, m_stopReason});
    }
}

} // namespace assistant
