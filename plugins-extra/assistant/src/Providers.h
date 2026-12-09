#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QNetworkRequest>
#include <QSet>
#include <QString>
#include <QStringList>

#include <vector>

namespace assistant {

// How a provider is spoken to. OpenAICompatible: LM Studio, llama.cpp's server, vLLM,
// OpenRouter and the like (POST /v1/chat/completions). ClaudeCode: the installed `claude`
// program, signed in with the user's subscription (no API key); `baseUrl` is its path.
enum class ProviderKind { Anthropic, OpenAI, Gemini, Ollama, OpenAICompatible, ClaudeCode };

QString kindKey(ProviderKind kind); // "anthropic", "openai", "gemini", "ollama", "compatible", "claudecode"
ProviderKind kindOf(const QString &key);

// One place to send chats to: a company's API or a local server.
struct Provider
{
    QString id;   // stable: "anthropic", "openai", "gemini", "ollama", "custom-<n>"
    ProviderKind kind = ProviderKind::OpenAICompatible;
    QString name; // shown: "Claude", "ChatGPT", "Gemini", "Ollama"
    QString baseUrl;
    bool enabled = true;
    QStringList models; // known model ids, fetched or typed

    // Cloud providers need a key; Ollama and local servers do not (a compatible one may).
    bool needsKey() const { return kind == ProviderKind::Anthropic || kind == ProviderKind::OpenAI || kind == ProviderKind::Gemini; }
    // On this computer or in the local network (allowed in w+'s offline mode).
    bool isLocal() const;
    bool isBuiltIn() const { return !id.startsWith(QLatin1String("custom-")); }

    QJsonObject toJson() const;
    static Provider fromJson(const QJsonObject &object);
    // Claude, ChatGPT, Gemini (disabled until they have a key) and Ollama.
    static std::vector<Provider> defaults();
};

struct ChatMessage
{
    enum class Role { User, Assistant };
    Role role = Role::User;
    QString text;
    // The message as content blocks in Claude's form, the chat's common form for every provider:
    // Claude's answer as it came (thinking blocks with their signatures, text, tool calls; sent
    // back unchanged, as the API wants), other providers' answers as text and tool_use blocks
    // (Gemini's "thought_signature" kept in them), the tools' results as tool_result blocks.
    // Each provider's request is made from it, so the model may change during a chat. Empty: `text`.
    QJsonArray anthropicContent;
};

struct ChatRequest
{
    QString model;
    QString system;
    std::vector<ChatMessage> messages;
    QString effort; // Claude: "low" ... "max"; empty: the model's default
    int maxTokens = 32000;
    // Claude Code: it keeps the conversation itself; only the last message is sent.
    QString workingDirectory; // where it runs (and finds CLAUDE.md)
    QString sessionId;        // a UUID
    bool resume = false;      // continue `sessionId` (else start it)
    QString mcpConfig;        // w+'s tools (McpServer::claudeConfig); empty: none
    bool readFiles = true;    // its own Read, Glob, Grep (off while secrets are masked)
    // The tools the model may call (ToolBox::definitions, in Claude's form; converted for the
    // others); empty: none. Not for Claude Code (it has `mcpConfig`).
    QJsonArray tools;
    // Added to the system prompt when `tools` are sent (not when a model cannot take them).
    QString toolInstructions;
};

struct HttpCall
{
    QNetworkRequest request;
    QByteArray verb = "GET";
    QByteArray body;
};

namespace Protocol {

// A streamed chat answer.
HttpCall chat(const Provider &provider, const QString &key, const ChatRequest &request);
// The provider's models.
HttpCall models(const Provider &provider, const QString &key);
// Model ids from the answer of models(); for OpenAI only the chat models, newest names first.
QStringList parseModels(ProviderKind kind, const QByteArray &json);
// The message of an error answer of any provider ({"error": {"message": ...}}, {"error": "..."}).
QString errorText(const QByteArray &body);
// Claude models that refuse now and then: fallbacks: "default" (server-side, beta).
bool usesServerFallback(const QString &model);

} // namespace Protocol

namespace ClaudeCode {

// The `claude` program: the provider's path, else on the PATH or in ~/.local/bin.
QString program(const Provider &provider);
// Print mode with streamed JSON; only reading tools (Read, Glob, Grep; none without
// `readFiles`), no MCP tools (the
// user's servers and the claude.ai connectors: also ENABLE_CLAUDEAI_MCP_SERVERS=false in the
// environment), nothing that would ask for permission.
QStringList arguments(const ChatRequest &request);
// The aliases Claude Code knows; they always mean the newest model of the family.
QStringList models();

} // namespace ClaudeCode

// What a streamed answer brings, chunk by chunk.
struct StreamEvent
{
    enum class Type { Text, Thinking, Done, Error, Activity, Limit };
    Type type = Type::Text;
    QString text;       // Text: the new part; Error: the message; Activity: "Read: src/a.cpp";
                        // Limit: the window ("five_hour", "seven_day")
    QString stopReason; // Done: "end_turn", "max_tokens", "refusal", "stop", ...
    double value = -1;  // Limit: how much of it is used (0..1)
};

// A tool the model wants called (from its answer).
struct ToolCall
{
    QString id;
    QString name;
    QJsonObject input;
    bool invalid = false; // its input was no valid JSON (cut off)
};

// "edit_document: a.jsx": a tool call for the chat (its name without "mcp__wplus__").
QString activityText(const QString &name, const QJsonObject &input);

// Turns the bytes of a streamed answer (server-sent events or Ollama's JSON lines) into events.
class StreamDecoder
{
public:
    explicit StreamDecoder(ProviderKind kind) : m_kind(kind) {}
    std::vector<StreamEvent> feed(const QByteArray &bytes);
    // The answer ended: what is left in the buffer, and Done if no event said so.
    std::vector<StreamEvent> finish();
    // The content blocks of the answer (see ChatMessage::anthropicContent).
    QJsonArray anthropicContent() const;
    bool isDone() const { return m_done; }
    // Claude Code: the session the answer belongs to.
    QString sessionId() const { return m_sessionId; }
    // The tools the answer calls.
    std::vector<ToolCall> toolCalls() const;

private:
    void line(const QByteArray &line, std::vector<StreamEvent> &events);
    void anthropic(const QJsonObject &object, std::vector<StreamEvent> &events);
    void claudeCode(const QJsonObject &object, std::vector<StreamEvent> &events);
    void openAi(const QJsonObject &object, std::vector<StreamEvent> &events);
    void gemini(const QJsonObject &object, std::vector<StreamEvent> &events);
    void ollama(const QJsonObject &object, std::vector<StreamEvent> &events);
    // Other providers: text joins the last text block; a tool call becomes a tool_use block.
    void addText(const QString &text);
    void addToolCall(QString id, const QString &name, const QJsonObject &input, bool invalid,
                     const QString &signature, std::vector<StreamEvent> &events);
    // OpenAI: the tool calls streamed so far become blocks.
    void endOpenAiCalls(std::vector<StreamEvent> &events);

    ProviderKind m_kind;
    QByteArray m_buffer;
    bool m_done = false;
    QString m_stopReason;
    std::vector<QJsonObject> m_blocks; // Claude's content blocks by index
    QHash<int, QString> m_partialJson; // tool calls' input as it streams in, by block index
    QSet<int> m_invalidInput;
    // OpenAI: tool calls as they stream in, by their index (id, name, arguments so far).
    QMap<int, QJsonObject> m_openAiCalls;
    int m_toolCalls = 0; // tool_use blocks of other providers
    // Claude Code: one answer may be several messages (with tool calls between them).
    QString m_sessionId;
    bool m_textSeen = false;      // some text was given out
    bool m_breakPending = false;  // a new message began: a blank line before its text
    bool m_partialText = false;   // this message's text came in parts already
};

} // namespace assistant
