#include "ChatSession.h"
#include "CliTools.h"
#include "McpServer.h"
#include "ProjectContext.h"
#include "Providers.h"
#include "SecretMask.h"
#include "GitTools.h"
#include "Tools.h"
#include "UserTools.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUuid>
#include <QXmlStreamReader>

using namespace assistant;

namespace {

ToolResult runLater(ToolBox &tools, const QString &name, const QJsonObject &input)
{
    std::optional<ToolResult> result;
    tools.start(name, input, [&result](const ToolResult &r) { result = r; });
    if (!QTest::qWaitFor([&result] { return result.has_value(); }, 30000))
        return {QStringLiteral("no answer"), true};
    return *result;
}

// The tools' stand-in for w+: documents in memory, proposals kept as working copies.
class FakeToolHost : public ToolHost
{
public:
    struct Doc
    {
        DocumentInfo info;
        QString text;
        std::optional<QString> proposal;
    };
    std::vector<Doc> docs;
    QStringList proposedTitles;
    QStringList structureCalls;
    // The API menu, commands and the user's answers.
    std::vector<ApiRequestItem> requests;
    std::vector<ApiSend> sent;
    QStringList questions;
    bool agree = true;
    QStringList commandsRun;

    std::vector<ApiRequestItem> apiRequests() override { return requests; }
    QString apiEnvironment() override { return QStringLiteral("Dev"); }
    void sendApi(const ApiSend &request, std::function<void(const ApiAnswer &)> done) override
    {
        sent.push_back(request);
        ApiAnswer answer;
        answer.sent = true;
        answer.status = 200;
        answer.reason = "OK";
        answer.headers = {"Content-Type: application/json"};
        answer.body = "{\"ok\": true, \"key\": \"{{token}}\"}";
        answer.method = request.method;
        answer.url = request.url;
        QTimer::singleShot(5, [done, answer] { done(answer); });
    }
    bool runCommand(const QString &id) override
    {
        if (id != "sortKeys")
            return false;
        commandsRun << id;
        return true;
    }
    void confirm(const QString &title, const QString &question, const QString &details, std::function<void(bool)> done) override
    {
        Q_UNUSED(title);
        questions << question + "\n" + details;
        QTimer::singleShot(5, [done, yes = agree] { done(yes); });
    }

    void structure(const QString &document, const QString &path, int maxEntries,
                   std::function<void(const StructureResult &)> done) override
    {
        structureCalls << document + "|" + path + "|" + QString::number(maxEntries);
        StructureResult result;
        if (path == "bad") {
            result.error = "Not a valid JSONPath/XPath: x";
        } else if (path.isEmpty()) {
            result = {true, {}, "json", {{"users", "[2]", 0, 1}, {"name", {}, 1, 2}}, false};
        } else {
            result = {true, {}, "json", {{"$.users[0].name", "\"Ann\"", 0, 2}}, true};
        }
        QTimer::singleShot(10, [done, result] { done(result); });
    }

    Doc *find(const QString &key)
    {
        for (Doc &d : docs)
            if ((d.info.filePath.isEmpty() ? d.info.name : d.info.filePath) == key)
                return &d;
        return nullptr;
    }
    std::vector<DocumentInfo> documents() override
    {
        std::vector<DocumentInfo> list;
        for (const Doc &d : docs) {
            DocumentInfo info = d.info;
            info.proposal = d.proposal.has_value();
            list.push_back(info);
        }
        return list;
    }
    std::optional<QString> text(const QString &key) override
    {
        if (Doc *d = find(key))
            return d->text;
        return std::nullopt;
    }
    std::optional<QString> proposal(const QString &key) override
    {
        if (Doc *d = find(key))
            return d->proposal;
        return std::nullopt;
    }
    bool propose(const QString &key, const QString &text, const QString &title) override
    {
        Doc *d = find(key);
        if (!d && QFileInfo(key).isFile()) { // w+ opens the file
            QFile file(key);
            if (!file.open(QIODevice::ReadOnly))
                return false;
            docs.push_back({{key, QFileInfo(key).fileName(), QString(), false, false, false}, QString::fromUtf8(file.readAll()), {}});
            d = &docs.back();
        } else if (!d && QFileInfo(key).isAbsolute() && !QFileInfo::exists(key) && QFileInfo(key).dir().exists()) {
            docs.push_back({{key, QFileInfo(key).fileName(), QString(), false, false, false}, QString(), {}}); // a new file's tab
            d = &docs.back();
        }
        if (!d)
            return false;
        d->proposal = text;
        proposedTitles << title;
        return true;
    }
};

QJsonObject bodyOf(const HttpCall &call)
{
    return QJsonDocument::fromJson(call.body).object();
}

Provider provider(ProviderKind kind, const QString &url)
{
    Provider p;
    p.id = QStringLiteral("test");
    p.kind = kind;
    p.name = QStringLiteral("Test");
    p.baseUrl = url;
    return p;
}

ChatRequest twoTurns()
{
    ChatRequest request;
    request.model = QStringLiteral("model-x");
    request.system = QStringLiteral("Be brief.");
    request.messages = {{ChatMessage::Role::User, QStringLiteral("Hi"), {}},
                        {ChatMessage::Role::Assistant, QStringLiteral("Hello"), {}},
                        {ChatMessage::Role::User, QStringLiteral("Again"), {}}};
    return request;
}

QString joinedText(const std::vector<StreamEvent> &events)
{
    QString text;
    for (const StreamEvent &event : events)
        if (event.type == StreamEvent::Type::Text)
            text += event.text;
    return text;
}

// Answers every request on 127.0.0.1 with one fixed HTTP response; keeps the last request.
class FakeServer : public QTcpServer
{
public:
    QByteArray response;
    QList<QByteArray> queue; // answered first, one per request
    QByteArray lastRequest;
    QList<QByteArray> bodies; // of every request

    FakeServer()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            QTcpSocket *socket = nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                lastRequest += socket->readAll();
                const qsizetype head = lastRequest.indexOf("\r\n\r\n");
                if (head < 0)
                    return;
                const QByteArray length = QByteArray("content-length: ");
                const qsizetype at = lastRequest.toLower().indexOf(length);
                const int expected = at < 0 ? 0 : lastRequest.mid(at + length.size(), lastRequest.indexOf("\r\n", at) - at - length.size()).toInt();
                if (lastRequest.size() - head - 4 < expected)
                    return;
                bodies << lastRequest.mid(head + 4, expected);
                lastRequest.clear();
                socket->write(queue.isEmpty() ? response : queue.takeFirst());
                socket->disconnectFromHost();
            });
        });
    }
    QString url() const { return QStringLiteral("http://127.0.0.1:%1").arg(serverPort()); }
};

QByteArray httpResponse(int status, const QByteArray &type, const QByteArray &body)
{
    return "HTTP/1.1 " + QByteArray::number(status) + (status == 200 ? " OK" : " Error") + "\r\nContent-Type: " + type
           + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

} // namespace

class AssistantTest : public QObject
{
    Q_OBJECT

private slots:
    void anthropicRequest()
    {
        ChatRequest request = twoTurns();
        request.effort = QStringLiteral("high");
        request.messages[1].anthropicContent = QJsonArray{QJsonObject{{"type", "thinking"}, {"thinking", ""}, {"signature", "sig"}},
                                                          QJsonObject{{"type", "text"}, {"text", "Hello"}}};
        const HttpCall call = Protocol::chat(provider(ProviderKind::Anthropic, "https://api.anthropic.com/"), "k", request);
        QCOMPARE(call.verb, QByteArray("POST"));
        QCOMPARE(call.request.url().toString(), QStringLiteral("https://api.anthropic.com/v1/messages"));
        QCOMPARE(call.request.rawHeader("x-api-key"), QByteArray("k"));
        QCOMPARE(call.request.rawHeader("anthropic-version"), QByteArray("2026-10-21"));
        QVERIFY(!call.request.hasRawHeader("anthropic-beta")); // model-x: no server-side fallback
        const QJsonObject body = bodyOf(call);
        QCOMPARE(body["model"].toString(), QStringLiteral("model-x"));
        QVERIFY(body["stream"].toBool());
        QCOMPARE(body["max_tokens"].toInt(), 32000);
        QVERIFY(!body.contains("temperature"));
        QCOMPARE(body["system"].toArray().at(0)["text"].toString(), QStringLiteral("Be brief."));
        QCOMPARE(body["system"].toArray().at(0)["cache_control"]["type"].toString(), QStringLiteral("ephemeral"));
        QCOMPARE(body["output_config"]["effort"].toString(), QStringLiteral("high"));
        const QJsonArray messages = body["messages"].toArray();
        QCOMPARE(messages.size(), 3);
        // Claude's own blocks go back unchanged, the thinking block with its signature.
        QCOMPARE(messages[1]["content"].toArray().at(0)["signature"].toString(), QStringLiteral("sig"));
        QCOMPARE(messages[2]["content"].toString(), QStringLiteral("Again"));

        request.model = QStringLiteral("claude-opus-5-5");
        const HttpCall opus = Protocol::chat(provider(ProviderKind::Anthropic, "https://api.anthropic.com"), "k", request);
        QCOMPARE(opus.request.rawHeader("anthropic-beta"), QByteArray("server-side-fallback-2026-07-01"));
        QCOMPARE(bodyOf(opus)["fallbacks"].toString(), QStringLiteral("default"));
    }

    void otherRequests()
    {
        const ChatRequest request = twoTurns();
        HttpCall call = Protocol::chat(provider(ProviderKind::OpenAI, "https://api.openai.com/v1"), "k", request);
        QCOMPARE(call.request.url().toString(), QStringLiteral("https://api.openai.com/v1/chat/completions"));
        QCOMPARE(call.request.rawHeader("Authorization"), QByteArray("Bearer k"));
        const QJsonArray messages = bodyOf(call)["messages"].toArray();
        QCOMPARE(messages.size(), 4);
        QCOMPARE(messages[0]["role"].toString(), QStringLiteral("system"));
        QCOMPARE(messages[2]["role"].toString(), QStringLiteral("assistant"));

        call = Protocol::chat(provider(ProviderKind::OpenAICompatible, "http://localhost:1234"), QString(), request);
        QVERIFY(!call.request.hasRawHeader("Authorization"));

        call = Protocol::chat(provider(ProviderKind::Gemini, "https://generativelanguage.googleapis.com"), "g", request);
        QCOMPARE(call.request.url().toString(),
                 QStringLiteral("https://generativelanguage.googleapis.com/v1beta/models/model-x:streamGenerateContent?alt=sse"));
        QCOMPARE(call.request.rawHeader("x-goog-api-key"), QByteArray("g"));
        const QJsonObject gemini = bodyOf(call);
        QCOMPARE(gemini["systemInstruction"]["parts"].toArray().at(0)["text"].toString(), QStringLiteral("Be brief."));
        QCOMPARE(gemini["contents"].toArray().at(1)["role"].toString(), QStringLiteral("model"));

        call = Protocol::chat(provider(ProviderKind::Ollama, "http://localhost:11434"), QString(), request);
        QCOMPARE(call.request.url().toString(), QStringLiteral("http://localhost:11434/api/chat"));
        QCOMPARE(bodyOf(call)["messages"].toArray().size(), 4);
    }

    void toolRequestsOfEveryProvider()
    {
        // A chat with a tool round (in the common form) goes to each provider in its own form.
        ChatRequest request = twoTurns();
        request.tools = ToolBox::definitions();
        request.toolInstructions = QStringLiteral(" Use the tools.");
        const QJsonArray assistantBlocks{
            QJsonObject{{"type", "text"}, {"text", "Ich lese."}},
            QJsonObject{{"type", "tool_use"}, {"id", "c1"}, {"name", "read_document"}, {"input", QJsonObject{{"document", "a.js"}}},
                        {"thought_signature", "sig-g"}}};
        const QJsonArray resultBlocks{QJsonObject{{"type", "tool_result"}, {"tool_use_id", "c1"}, {"content", "1: x"}}};
        request.messages.insert(request.messages.end() - 1, ChatMessage{ChatMessage::Role::Assistant, "Ich lese.", assistantBlocks});
        request.messages.insert(request.messages.end() - 1, ChatMessage{ChatMessage::Role::User, QString(), resultBlocks});

        const QJsonObject openai = bodyOf(Protocol::chat(provider(ProviderKind::OpenAI, "https://api.openai.com"), "k", request));
        QCOMPARE(openai["tools"].toArray().size(), ToolBox::definitions().size());
        QCOMPARE(openai["tools"][0]["type"].toString(), QStringLiteral("function"));
        QCOMPARE(openai["tools"][1]["function"]["name"].toString(), QStringLiteral("read_document"));
        QVERIFY(openai["tools"][1]["function"]["parameters"]["properties"].toObject().contains("document"));
        const QJsonArray messages = openai["messages"].toArray();
        QCOMPARE(messages[0]["content"].toString(), QStringLiteral("Be brief. Use the tools."));
        QCOMPARE(messages.size(), 6); // system, user, assistant, assistant+call, tool, user
        QCOMPARE(messages[3]["tool_calls"][0]["id"].toString(), QStringLiteral("c1"));
        QCOMPARE(messages[3]["tool_calls"][0]["function"]["arguments"].toString(), QStringLiteral("{\"document\":\"a.js\"}"));
        QCOMPARE(messages[4]["role"].toString(), QStringLiteral("tool"));
        QCOMPARE(messages[4]["tool_call_id"].toString(), QStringLiteral("c1"));
        QCOMPARE(messages[4]["content"].toString(), QStringLiteral("1: x"));
        QCOMPARE(messages[5]["content"].toString(), QStringLiteral("Again"));

        const QJsonObject ollama = bodyOf(Protocol::chat(provider(ProviderKind::Ollama, "http://localhost:11434"), QString(), request));
        const QJsonArray ollamaMessages = ollama["messages"].toArray();
        QCOMPARE(ollamaMessages[3]["tool_calls"][0]["function"]["arguments"]["document"].toString(), QStringLiteral("a.js"));
        QCOMPARE(ollamaMessages[4]["tool_name"].toString(), QStringLiteral("read_document"));
        QVERIFY(ollama.contains("tools"));

        const QJsonObject gemini = bodyOf(Protocol::chat(provider(ProviderKind::Gemini, "https://g"), "k", request));
        QCOMPARE(gemini["tools"][0]["functionDeclarations"].toArray().size(), ToolBox::definitions().size());
        QVERIFY(gemini["tools"][0]["functionDeclarations"][1]["parametersJsonSchema"].isObject());
        const QJsonArray contents = gemini["contents"].toArray();
        QCOMPARE(contents.size(), 5);
        const QJsonArray modelParts = contents[2]["parts"].toArray();
        QCOMPARE(modelParts[0]["text"].toString(), QStringLiteral("Ich lese."));
        QCOMPARE(modelParts[1]["functionCall"]["name"].toString(), QStringLiteral("read_document"));
        QCOMPARE(modelParts[1]["thoughtSignature"].toString(), QStringLiteral("sig-g"));
        QCOMPARE(contents[3]["role"].toString(), QStringLiteral("user"));
        QCOMPARE(contents[3]["parts"][0]["functionResponse"]["name"].toString(), QStringLiteral("read_document"));
        QCOMPARE(contents[3]["parts"][0]["functionResponse"]["response"]["result"].toString(), QStringLiteral("1: x"));

        // Claude gets its form, without Gemini's signature.
        const QJsonObject claude = bodyOf(Protocol::chat(provider(ProviderKind::Anthropic, "https://a"), "k", request));
        const QJsonObject call = claude["messages"][2]["content"][1].toObject();
        QCOMPARE(call["type"].toString(), QStringLiteral("tool_use"));
        QVERIFY(!call.contains("thought_signature"));
        QCOMPARE(claude["system"][0]["text"].toString(), QStringLiteral("Be brief. Use the tools."));

        // Without tools: neither they nor their instructions.
        request.tools = {};
        const QJsonObject plain = bodyOf(Protocol::chat(provider(ProviderKind::OpenAI, "https://api.openai.com"), "k", request));
        QVERIFY(!plain.contains("tools"));
        QCOMPARE(plain["messages"][0]["content"].toString(), QStringLiteral("Be brief."));
    }

    void toolCallsInEveryStream()
    {
        // OpenAI: in pieces, two calls at once.
        StreamDecoder openai(ProviderKind::OpenAI);
        std::vector<StreamEvent> events = openai.feed(
            "data: {\"choices\":[{\"delta\":{\"content\":\"Moment.\"}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_a\",\"type\":\"function\",\"function\":{\"name\":\"read_document\",\"arguments\":\"\"}}]}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"{\\\"docu\"}}]}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":1,\"id\":\"call_b\",\"function\":{\"name\":\"git_status\",\"arguments\":\"{}\"}}]}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"ment\\\":\\\"a.js\\\"}\"}}]}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\n"
            "data: [DONE]\n\n");
        QCOMPARE(events.back().stopReason, QStringLiteral("tool_use"));
        std::vector<ToolCall> calls = openai.toolCalls();
        QCOMPARE(calls.size(), size_t(2));
        QCOMPARE(calls[0].id, QStringLiteral("call_a"));
        QCOMPARE(calls[0].input.value("document").toString(), QStringLiteral("a.js"));
        QCOMPARE(calls[1].name, QStringLiteral("git_status"));
        const QJsonArray content = openai.anthropicContent();
        QCOMPARE(content[0]["text"].toString(), QStringLiteral("Moment."));
        QCOMPARE(content.size(), 3);

        StreamDecoder cut(ProviderKind::OpenAICompatible);
        cut.feed("data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"x\",\"function\":{\"name\":\"edit_document\",\"arguments\":\"{\\\"do\"}}]}}]}\n\n");
        events = cut.finish(); // the stream broke off
        QCOMPARE(events.back().stopReason, QStringLiteral("tool_use"));
        QVERIFY(cut.toolCalls().front().invalid);

        // Gemini: whole calls with a thought signature, "STOP" at the end.
        StreamDecoder gemini(ProviderKind::Gemini);
        gemini.feed("data: {\"candidates\":[{\"content\":{\"parts\":[{\"functionCall\":{\"name\":\"read_document\",\"args\":{\"document\":\"b.md\"}},"
                    "\"thoughtSignature\":\"sig1\"}]},\"finishReason\":\"STOP\"}]}\n\n");
        events = gemini.finish();
        QCOMPARE(events.back().stopReason, QStringLiteral("tool_use"));
        calls = gemini.toolCalls();
        QCOMPARE(calls.size(), size_t(1));
        QCOMPARE(calls[0].input.value("document").toString(), QStringLiteral("b.md"));
        QVERIFY(!calls[0].id.isEmpty());
        QCOMPARE(QJsonValue(gemini.anthropicContent().at(0))["thought_signature"].toString(), QStringLiteral("sig1"));

        // Ollama: the calls in one line, "stop" at the end.
        StreamDecoder ollama(ProviderKind::Ollama);
        events = ollama.feed("{\"message\":{\"role\":\"assistant\",\"content\":\"\",\"tool_calls\":[{\"function\":{\"name\":\"list_documents\",\"arguments\":{}}}]},\"done\":false}\n"
                             "{\"message\":{\"role\":\"assistant\",\"content\":\"\"},\"done\":true,\"done_reason\":\"stop\"}\n");
        QCOMPARE(events.back().stopReason, QStringLiteral("tool_use"));
        QCOMPARE(ollama.toolCalls().front().name, QStringLiteral("list_documents"));
        QCOMPARE(int(events.front().type), int(StreamEvent::Type::Activity));
    }

    void localToolRoundsAndModelsWithoutTools()
    {
        // An OpenAI-compatible server calls a tool; the session asks again with the result.
        FakeServer server;
        server.queue << httpResponse(200, "text/event-stream",
                                     "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"t1\",\"function\":{\"name\":\"read_document\",\"arguments\":\"{\\\"document\\\":\\\"a.js\\\"}\"}}]}}]}\n\n"
                                     "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\n"
                                     "data: [DONE]\n\n")
                     << httpResponse(200, "text/event-stream",
                                     "data: {\"choices\":[{\"delta\":{\"content\":\"Fertig.\"},\"finish_reason\":\"stop\"}]}\n\n"
                                     "data: [DONE]\n\n");
        ChatSession session;
        QStringList ran;
        session.setToolRunner([&](const QString &name, const QJsonObject &input, ToolDone done) {
            ran << name + ":" + input.value("document").toString();
            done(ToolResult{"LINE 1", false});
        });
        QSignalSpy finished(&session, &ChatSession::finished);
        QSignalSpy activity(&session, &ChatSession::activity);
        ChatRequest request = twoTurns();
        request.tools = ToolBox::definitions();
        session.send(provider(ProviderKind::OpenAICompatible, server.url()), QString(), request);
        QVERIFY(finished.wait(10000));
        QCOMPARE(ran, QStringList{"read_document:a.js"});
        QCOMPARE(server.bodies.size(), 2);
        const QJsonArray messages = QJsonDocument::fromJson(server.bodies.at(1)).object()["messages"].toArray();
        QCOMPARE(messages.last()["role"].toString(), QStringLiteral("tool"));
        QCOMPARE(messages.last()["tool_call_id"].toString(), QStringLiteral("t1"));
        QCOMPARE(messages.last()["content"].toString(), QStringLiteral("LINE 1"));

        // Ollama with a model without tools: asked again without them, and from then on.
        server.bodies.clear();
        server.queue << httpResponse(400, "application/json", "{\"error\":\"registry.ollama.ai/library/gemma3:1b does not support tools\"}")
                     << httpResponse(200, "application/x-ndjson", "{\"message\":{\"content\":\"Hi\"},\"done\":true,\"done_reason\":\"stop\"}\n")
                     << httpResponse(200, "application/x-ndjson", "{\"message\":{\"content\":\"Ho\"},\"done\":true,\"done_reason\":\"stop\"}\n");
        QSignalSpy failed(&session, &ChatSession::failed);
        session.send(provider(ProviderKind::Ollama, server.url()), QString(), request);
        QVERIFY(finished.wait(10000));
        QCOMPARE(failed.size(), 0);
        QCOMPARE(server.bodies.size(), 2);
        QVERIFY(QJsonDocument::fromJson(server.bodies.at(0)).object().contains("tools"));
        QVERIFY(!QJsonDocument::fromJson(server.bodies.at(1)).object().contains("tools"));
        QVERIFY(activity.last().at(0).toString().contains("tools"));
        session.send(provider(ProviderKind::Ollama, server.url()), QString(), request);
        QVERIFY(finished.wait(10000));
        QCOMPARE(server.bodies.size(), 3);
        QVERIFY(!QJsonDocument::fromJson(server.bodies.at(2)).object().contains("tools"));
    }

    void anthropicStream()
    {
        StreamDecoder decoder(ProviderKind::Anthropic);
        const QByteArray stream =
            "event: message_start\r\ndata: {\"type\":\"message_start\",\"message\":{\"id\":\"m\"}}\r\n\r\n"
            "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\",\"signature\":\"\"}}\n\n"
            "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"signature_delta\",\"signature\":\"abc\"}}\n\n"
            "event: content_block_start\ndata: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
            "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"text_delta\",\"text\":\"Hal\"}}\n\n"
            "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"text_delta\",\"text\":\"lo ü\"}}\n\n"
            "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n"
            "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n";
        // In small pieces: lines (and UTF-8 characters) are cut anywhere.
        std::vector<StreamEvent> events;
        for (qsizetype i = 0; i < stream.size(); i += 7)
            for (StreamEvent &event : decoder.feed(stream.mid(i, 7)))
                events.push_back(event);
        QCOMPARE(joinedText(events), QString::fromUtf8("Hallo ü"));
        QCOMPARE(int(events.front().type), int(StreamEvent::Type::Thinking));
        QCOMPARE(int(events.back().type), int(StreamEvent::Type::Done));
        QCOMPARE(events.back().stopReason, QStringLiteral("end_turn"));
        const QJsonArray content = decoder.anthropicContent();
        QCOMPARE(content.size(), 2);
        QCOMPARE(content[0]["signature"].toString(), QStringLiteral("abc"));
        QCOMPARE(content[1]["text"].toString(), QString::fromUtf8("Hallo ü"));
        QVERIFY(decoder.finish().empty());

        StreamDecoder failing(ProviderKind::Anthropic);
        const auto error = failing.feed("event: error\ndata: {\"type\":\"error\",\"error\":{\"type\":\"overloaded_error\",\"message\":\"Overloaded\"}}\n\n");
        QCOMPARE(error.size(), size_t(1));
        QCOMPARE(int(error[0].type), int(StreamEvent::Type::Error));
        QCOMPARE(error[0].text, QStringLiteral("Overloaded"));
    }

    void otherStreams()
    {
        StreamDecoder openai(ProviderKind::OpenAI);
        auto events = openai.feed("data: {\"choices\":[{\"delta\":{\"role\":\"assistant\",\"content\":\"\"}}]}\n\n"
                                  "data: {\"choices\":[{\"delta\":{\"content\":\"Hi\"}}]}\n\n"
                                  "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"length\"}]}\n\n"
                                  "data: [DONE]\n\n");
        QCOMPARE(joinedText(events), QStringLiteral("Hi"));
        QCOMPARE(events.back().stopReason, QStringLiteral("length"));

        StreamDecoder gemini(ProviderKind::Gemini);
        events = gemini.feed("data: {\"candidates\":[{\"content\":{\"role\":\"model\",\"parts\":[{\"text\":\"A\"}]}}]}\r\n\r\n"
                             "data: {\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"B\"}]},\"finishReason\":\"STOP\"}]}\r\n\r\n");
        QCOMPARE(joinedText(events), QStringLiteral("AB"));
        events = gemini.finish(); // Gemini's stream just ends
        QCOMPARE(events.size(), size_t(1));
        QCOMPARE(events[0].stopReason, QStringLiteral("STOP"));

        StreamDecoder ollama(ProviderKind::Ollama);
        events = ollama.feed("{\"message\":{\"role\":\"assistant\",\"content\":\"Gu\"},\"done\":false}\n"
                             "{\"message\":{\"role\":\"assistant\",\"content\":\"t\"},\"done\":false}\n"
                             "{\"message\":{\"role\":\"assistant\",\"content\":\"\"},\"done\":true,\"done_reason\":\"stop\"}");
        QCOMPARE(joinedText(events), QStringLiteral("Gut"));
        events = ollama.finish(); // the last line came without its line feed
        QCOMPARE(events.size(), size_t(1));
        QCOMPARE(int(events[0].type), int(StreamEvent::Type::Done));
    }

    void models()
    {
        QCOMPARE(Protocol::parseModels(ProviderKind::Anthropic, "{\"data\":[{\"id\":\"claude-opus-5-5\"},{\"id\":\"claude-haiku-5-5\"}]}"),
                 (QStringList{"claude-opus-5-5", "claude-haiku-5-5"}));
        QCOMPARE(Protocol::parseModels(ProviderKind::OpenAI,
                                       "{\"data\":[{\"id\":\"gpt-a\"},{\"id\":\"text-embedding-3\"},{\"id\":\"gpt-a-tts\"},{\"id\":\"o3\"},{\"id\":\"dall-e-3\"}]}"),
                 (QStringList{"o3", "gpt-a"}));
        QCOMPARE(Protocol::parseModels(ProviderKind::Gemini,
                                       "{\"models\":[{\"name\":\"models/gemini-x\",\"supportedGenerationMethods\":[\"generateContent\"]},"
                                       "{\"name\":\"models/embedding-1\",\"supportedGenerationMethods\":[\"embedContent\"]}]}"),
                 QStringList{"gemini-x"});
        QCOMPARE(Protocol::parseModels(ProviderKind::Ollama, "{\"models\":[{\"name\":\"llama3.2:latest\"}]}"), QStringList{"llama3.2:latest"});
        QCOMPARE(Protocol::errorText("{\"error\":{\"message\":\"invalid x-api-key\"}}"), QStringLiteral("invalid x-api-key"));
        QCOMPARE(Protocol::errorText("[{\"error\":{\"code\":400,\"message\":\"API key not valid\"}}]"), QStringLiteral("API key not valid"));
        QCOMPARE(Protocol::errorText("{\"error\":\"model not found\"}"), QStringLiteral("model not found"));
    }

    void localProviders()
    {
        QVERIFY(provider(ProviderKind::Ollama, "http://localhost:11434").isLocal());
        QVERIFY(provider(ProviderKind::OpenAICompatible, "http://127.0.0.1:1234").isLocal());
        QVERIFY(provider(ProviderKind::OpenAICompatible, "http://192.168.1.20:8000").isLocal());
        QVERIFY(provider(ProviderKind::OpenAICompatible, "http://gpu-box.local:8000").isLocal());
        QVERIFY(!provider(ProviderKind::Anthropic, "https://api.anthropic.com").isLocal());
        QVERIFY(!provider(ProviderKind::OpenAICompatible, "https://openrouter.ai/api").isLocal());
        const Provider round = Provider::fromJson(provider(ProviderKind::Gemini, "u").toJson());
        QCOMPARE(int(round.kind), int(ProviderKind::Gemini));
        QCOMPARE(round.baseUrl, QStringLiteral("u"));
    }

    void contextFiles()
    {
        QTemporaryDir dir;
        const auto write = [&](const QString &path, const QByteArray &text) {
            QDir().mkpath(QFileInfo(dir.filePath(path)).absolutePath());
            QFile file(dir.filePath(path));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(text);
        };
        write("home/.claude/CLAUDE.md", "user");
        write("repo/CLAUDE.md", "root");
        write("repo/AGENTS.md", "agents");
        write("repo/src/app/CLAUDE.md", "app");
        write("repo/src/app/.claude/CLAUDE.md", "dotclaude");
        write("repo/src/big/GEMINI.md", QByteArray(100, 'x'));
        QDir().mkpath(dir.filePath("repo/src/app/deep"));

        ContextOptions options;
        options.homeFolder = dir.filePath("home");
        const std::vector<ContextFile> files = findContextFiles(dir.filePath("repo/src/app/deep"), options);
        QStringList texts;
        for (const ContextFile &file : files)
            texts << file.text;
        // The user's own, then from the outside in.
        QCOMPARE(texts, (QStringList{"user", "root", "agents", "app", "dotclaude"}));

        options.homeFolder.clear();
        options.maxFileBytes = 10;
        const std::vector<ContextFile> big = findContextFiles(dir.filePath("repo/src/big"), options);
        QCOMPARE(big.back().text.size(), 10);
        QVERIFY(big.back().shortened);

        const QString prompt = systemPrompt(QStringLiteral("de_DE"), QStringLiteral("Symfony 7."), files);
        QVERIFY(prompt.contains("w+"));
        QVERIFY(prompt.contains("Answer in German"));
        QVERIFY(prompt.contains("Symfony 7."));
        QVERIFY(prompt.contains("dotclaude"));
        QVERIFY(prompt.indexOf("root") < prompt.indexOf(">\napp\n"));
        QVERIFY(!systemPrompt(QStringLiteral("en"), QString(), {}).contains("German"));
    }

    void editorText()
    {
        EditorInfo editor;
        editor.displayName = QStringLiteral("a.cpp");
        editor.language = QStringLiteral("cpp");
        editor.selection = QStringLiteral("int x;");
        const QString question = questionWithEditor(QStringLiteral("Explain"), editor);
        QVERIFY(question.startsWith("<selection name=\"a.cpp\" language=\"cpp\">\nint x;\n</selection>"));
        QVERIFY(question.endsWith("Explain"));
        QCOMPARE(questionWithEditor(QStringLiteral("Hi"), EditorInfo{}), QStringLiteral("Hi"));
        QCOMPARE(insertableText(QStringLiteral("Here:\n```cpp\nint y;\nint z;\n```\nDone.")), QStringLiteral("int y;\nint z;"));
        QCOMPARE(insertableText(QStringLiteral("  Just text. ")), QStringLiteral("Just text."));
    }

    void translationsAreComplete()
    {
        // Every text of the German file translated, every %n text with its plural forms in the
        // English one (tools/translations_de.py fills both after update_translations).
        // Every language w+ ships has a file.
        const QDir folder(QStringLiteral(ASSISTANT_SOURCE_DIR "/translations"));
        const QStringList names = folder.entryList({QStringLiteral("org.wplus.assistant_*.ts")}, QDir::Files);
        QCOMPARE(names.size(), 12);
        for (const QString &name : names) {
            const QString path = folder.filePath(name);
            QFile file(path);
            QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(path));
            QXmlStreamReader xml(&file);
            QString source;
            int messages = 0;
            while (!xml.atEnd()) {
                xml.readNext();
                if (!xml.isStartElement())
                    continue;
                if (xml.name() == QLatin1String("source")) {
                    source = xml.readElementText();
                } else if (xml.name() == QLatin1String("translation")) {
                    ++messages;
                    QVERIFY2(xml.attributes().value(QLatin1String("type")) != QLatin1String("unfinished"),
                             qPrintable(QStringLiteral("untranslated in %1: %2").arg(QFileInfo(path).fileName(), source)));
                    const QString text = xml.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
                    QVERIFY2(!text.isEmpty(), qPrintable(QStringLiteral("empty in %1: %2").arg(QFileInfo(path).fileName(), source)));
                }
            }
            QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
            QVERIFY(messages > 0);
        }
    }

    void secretsAreMasked()
    {
        SecretMask mask;
        // The values of keys named like secrets, in many notations.
        const QString text = QStringLiteral(
            "DB_PASSWORD=hunter2x\n"
            "spring.datasource.password = s3cr3t!\n"
            "{\"apiKey\": \"abc123def\", \"name\": \"Ann\"}\n"
            "client_secret: 'q-w-e-r-t'\n"
            "Server=db;User Id=sa;Password=P@ssw0rd;Database=x\n"
            "$config = ['db_pass' => 'phpPass1'];\n"
            "const dbPassword = \"camelCase9\";\n"
            "<password>xmlSecret</password>\n"
            "X-Api-Key: header-key-1\n");
        const QString masked = mask.mask(text);
        for (const char *secret : {"hunter2x", "s3cr3t!", "abc123def", "q-w-e-r-t", "P@ssw0rd", "phpPass1", "camelCase9",
                                   "xmlSecret", "header-key-1"})
            QVERIFY2(!masked.contains(QLatin1String(secret)), secret);
        QVERIFY(masked.contains(QStringLiteral("DB_PASSWORD=\u00abSECRET_1\u00bb")));
        QVERIFY(masked.contains(QStringLiteral("\"name\": \"Ann\"")));
        QVERIFY(masked.contains(QStringLiteral(";Database=x")));
        QCOMPARE(mask.count(), 9);
        QCOMPARE(mask.unmask(masked), text);

        // Token formats, credentials in URLs, Bearer, private keys.
        const QString tokens = QStringLiteral(
            "key sk-ant-api03-abcdefghijklmnopqrstuvwxyz0123\n"
            "gh ghp_abcdefghijklmnopqrstuvwxyz0123456789\n"
            "aws AKIAABCDEFGHIJKLMNOP\n"
            "jwt eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.SflKxwRJSMeKKF2QT4fwpMeJf36P\n"
            "url postgres://admin:topsecret9@db.example.com:5432/app\n"
            "Authorization: Bearer abc.def-123_456789\n"
            "-----BEGIN RSA PRIVATE KEY-----\nMIIEow\nIBAAK\n-----END RSA PRIVATE KEY-----\n");
        const QString maskedTokens = mask.mask(tokens);
        for (const char *secret : {"sk-ant-api03", "ghp_", "AKIAABCD", "eyJhbGci", "topsecret9", "abc.def-123", "MIIEow"})
            QVERIFY2(!maskedTokens.contains(QLatin1String(secret)), secret);
        QVERIFY(maskedTokens.contains(QStringLiteral("postgres://admin:\u00abSECRET_")));
        QVERIFY(maskedTokens.contains(QStringLiteral("-----BEGIN RSA PRIVATE KEY-----\n\u00abSECRET_")));
        QCOMPARE(mask.unmask(maskedTokens), tokens);

        // The same value keeps its placeholder; unknown placeholders stay.
        QCOMPARE(mask.mask(QStringLiteral("password=hunter2x")), QStringLiteral("password=\u00abSECRET_1\u00bb"));
        QCOMPARE(mask.unmask(QStringLiteral("\u00abSECRET_999\u00bb")), QStringLiteral("\u00abSECRET_999\u00bb"));

        // Not secrets: references, types, code, comparisons, prose words.
        const QString code = QStringLiteral(
            "password = os.environ[\"DB_PASSWORD\"]\n"
            "token = request.headers.get(\"x\")\n"
            "$password = $_POST['password'];\n"
            "password: ${DB_PASSWORD}\n"
            "secret: %env(APP_SECRET)%\n"
            "token: {{token}}\n"
            "password: str\n"
            "if (password == input) {}\n"
            "api_key = get_key()\n"
            "password: \"\"\n"
            "password = None\n"
            "tokenizer = load()\n"
            "compass = north\n"
            "The token is Basic knowledge here.\n");
        const int before = mask.count();
        QCOMPARE(mask.mask(code), code);
        QCOMPARE(mask.count(), before);

        // Tool input: every string inside.
        const QJsonObject input{{QStringLiteral("old_string"), QStringLiteral("pw=\u00abSECRET_1\u00bb")},
                                {QStringLiteral("list"), QJsonArray{QStringLiteral("\u00abSECRET_1\u00bb")}}};
        const QJsonObject real = mask.unmask(QJsonValue(input)).toObject();
        QCOMPARE(real.value("old_string").toString(), QStringLiteral("pw=hunter2x"));
        QCOMPARE(real.value("list").toArray().at(0).toString(), QStringLiteral("hunter2x"));

        // The user's patterns (a group: only the group), known values; a new chat forgets.
        mask.setPatterns({QStringLiteral("customer_id=(\\d+)"), QStringLiteral("INTERNAL-[A-Z]{4}"), QStringLiteral("(")});
        QCOMPARE(mask.patternErrors().size(), 1);
        mask.addKnownValue(QStringLiteral("my-real-api-key-42"));
        mask.addKnownValue(QStringLiteral("short"));
        const QString own = mask.mask(QStringLiteral("customer_id=12345 code INTERNAL-ABCD uses my-real-api-key-42 short"));
        QVERIFY(own.startsWith(QStringLiteral("customer_id=\u00abSECRET_")));
        QVERIFY(!own.contains(QStringLiteral("INTERNAL-ABCD")));
        QVERIFY(!own.contains(QStringLiteral("my-real-api-key-42")));
        QVERIFY(own.endsWith(QStringLiteral(" short")));
        mask.clear();
        QCOMPARE(mask.count(), 0);
        QCOMPARE(mask.unmask(QStringLiteral("\u00abSECRET_1\u00bb")), QStringLiteral("\u00abSECRET_1\u00bb"));
    }

    void claudeCodeWithoutItsReadingTools()
    {
        ChatRequest request = twoTurns();
        request.readFiles = false; // masking: files only through w+'s tools
        const QStringList args = ClaudeCode::arguments(request);
        QCOMPARE(args.at(args.indexOf("--tools") + 1), QString());
    }

    void commandLineTools()
    {
        // "wplus mcp" as a second server, a selection or all, never starting a window.
        const QString base = QStringLiteral("{\"mcpServers\":{\"wplus\":{\"type\":\"http\",\"url\":\"http://127.0.0.1:1/mcp\"}}}");
        QCOMPARE(withCliServer(base, CliTools::Off, "/opt/wplus/bin/wplus"), base);
        QCOMPARE(withCliServer(base, CliTools::Selection, QString()), base);
        const QJsonObject servers = QJsonDocument::fromJson(withCliServer(base, CliTools::Selection, "/opt/wplus/bin/wplus").toUtf8())
                                        .object().value("mcpServers").toObject();
        QVERIFY(servers.contains("wplus"));
        const QJsonObject cli = servers.value("wplus_cli").toObject();
        QCOMPARE(cli.value("type").toString(), QStringLiteral("stdio"));
        QCOMPARE(cli.value("command").toString(), QStringLiteral("/opt/wplus/bin/wplus"));
        const QJsonArray args = cli.value("args").toArray();
        QCOMPARE(args.first().toString(), QStringLiteral("mcp"));
        QVERIFY(args.contains(QStringLiteral("--no-start")));
        QString selection;
        for (qsizetype i = 0; i + 1 < args.size(); ++i)
            if (args.at(i).toString() == "--tools")
                selection = args.at(i + 1).toString();
        QVERIFY(selection.contains("doc_query") && selection.contains("re_*") && selection.contains("point"));
        QVERIFY(!selection.contains("edit_") && !selection.contains("settings_") && !selection.contains("bytes_write"));
        const QJsonArray all = QJsonDocument::fromJson(withCliServer(base, CliTools::All, "/w").toUtf8())
                                   .object().value("mcpServers").toObject().value("wplus_cli").toObject().value("args").toArray();
        QVERIFY(!all.contains(QStringLiteral("--tools")));
        QVERIFY(cliInstructions(CliTools::Off).isEmpty());
        QVERIFY(cliInstructions(CliTools::Selection).contains("doc_query"));
        QVERIFY(cliInstructions(CliTools::All).contains("propose"));
        QCOMPARE(cliToolsFrom(cliToolsName(CliTools::All)), CliTools::All);
        QCOMPARE(cliToolsFrom("nonsense"), CliTools::Selection);
    }

    void claudeCodeArguments()
    {
        ChatRequest request = twoTurns();
        request.model = QStringLiteral("opus");
        request.effort = QStringLiteral("high");
        request.sessionId = QStringLiteral("u-1");
        QStringList args = ClaudeCode::arguments(request);
        QVERIFY(args.contains("-p"));
        QCOMPARE(args.at(args.indexOf("--output-format") + 1), QStringLiteral("stream-json"));
        QVERIFY(args.contains("--include-partial-messages"));
        // Only reading, none of the user's MCP servers, nothing that asks.
        QCOMPARE(args.at(args.indexOf("--tools") + 1), QStringLiteral("Read,Glob,Grep"));
        QVERIFY(args.contains("--strict-mcp-config"));
        QCOMPARE(args.at(args.indexOf("--disallowedTools") + 1), QStringLiteral("mcp__*"));
        QCOMPARE(args.at(args.indexOf("--permission-prompts") + 1), QStringLiteral("none"));
        QCOMPARE(args.at(args.indexOf("--model") + 1), QStringLiteral("opus"));
        QCOMPARE(args.at(args.indexOf("--effort") + 1), QStringLiteral("high"));
        QCOMPARE(args.at(args.indexOf("--append-system-prompt") + 1), QStringLiteral("Be brief."));
        QCOMPARE(args.at(args.indexOf("--session-id") + 1), QStringLiteral("u-1"));
        QVERIFY(!args.contains("--resume"));
        request.resume = true;
        args = ClaudeCode::arguments(request);
        QCOMPARE(args.at(args.indexOf("--resume") + 1), QStringLiteral("u-1"));
        QVERIFY(!args.contains("--session-id"));
        QVERIFY(!args.contains("--dangerously-skip-permissions"));

        Provider claude = provider(ProviderKind::ClaudeCode, QStringLiteral("C:/x/claude.exe"));
        QCOMPARE(ClaudeCode::program(claude), QStringLiteral("C:/x/claude.exe"));
        QVERIFY(!claude.isLocal()); // it talks to Anthropic: not in offline mode
        QVERIFY(!claude.needsKey());
        QCOMPARE(Protocol::parseModels(ProviderKind::ClaudeCode, {}), (QStringList{"opus", "sonnet", "haiku", "fable"}));
    }

    void claudeCodeStream()
    {
        StreamDecoder decoder(ProviderKind::ClaudeCode);
        const QByteArray stream =
            "{\"type\":\"system\",\"subtype\":\"init\",\"session_id\":\"abc\"}\n"
            "{\"type\":\"stream_event\",\"event\":{\"type\":\"message_start\"},\"parent_tool_use_id\":null}\n"
            "{\"type\":\"stream_event\",\"event\":{\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\"}},\"parent_tool_use_id\":null}\n"
            "{\"type\":\"stream_event\",\"event\":{\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"text_delta\",\"text\":\"Ich lese.\"}},\"parent_tool_use_id\":null}\n"
            "{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"Ich lese.\"},{\"type\":\"tool_use\",\"name\":\"Grep\",\"input\":{\"pattern\":\"TODO\"}}]},\"parent_tool_use_id\":null}\n"
            "{\"type\":\"user\",\"message\":{\"content\":[{\"type\":\"tool_result\"}]},\"parent_tool_use_id\":null}\n"
            "{\"type\":\"stream_event\",\"event\":{\"type\":\"message_start\"},\"parent_tool_use_id\":null}\n"
            "{\"type\":\"stream_event\",\"event\":{\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"Fertig.\"}},\"parent_tool_use_id\":null}\n"
            "{\"duration_ms\":5,\"type\":\"result\",\"subtype\":\"success\",\"is_error\":false,\"stop_reason\":\"end_turn\",\"session_id\":\"abc\"}\n";
        std::vector<StreamEvent> events;
        for (qsizetype i = 0; i < stream.size(); i += 11)
            for (StreamEvent &event : decoder.feed(stream.mid(i, 11)))
                events.push_back(event);
        // The texts of both messages, a blank line between them; the tool call as activity.
        QCOMPARE(joinedText(events), QStringLiteral("Ich lese.\n\nFertig."));
        QVERIFY(std::any_of(events.begin(), events.end(), [](const StreamEvent &e) {
            return e.type == StreamEvent::Type::Activity && e.text == QLatin1String("Grep: TODO");
        }));
        QVERIFY(std::any_of(events.begin(), events.end(), [](const StreamEvent &e) { return e.type == StreamEvent::Type::Thinking; }));
        QCOMPARE(int(events.back().type), int(StreamEvent::Type::Done));
        QCOMPARE(decoder.sessionId(), QStringLiteral("abc"));

        // Without the parts (an older Claude Code): the text of the whole message.
        StreamDecoder whole(ProviderKind::ClaudeCode);
        events = whole.feed("{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"Hallo\"}]}}\n"
                            "{\"type\":\"result\",\"subtype\":\"error_max_turns\",\"is_error\":true}\n");
        QCOMPARE(joinedText(events), QStringLiteral("Hallo"));
        QCOMPARE(int(events.back().type), int(StreamEvent::Type::Error));
        QCOMPARE(events.back().text, QStringLiteral("error_max_turns"));
    }

    void claudeCodeProcess()
    {
        // The stand-in program, never the real Claude Code.
        Provider fake = provider(ProviderKind::ClaudeCode, QStringLiteral(FAKE_CLAUDE));
        QTemporaryDir folder;
        ChatSession session;
        QSignalSpy text(&session, &ChatSession::textAdded);
        QSignalSpy activity(&session, &ChatSession::activity);
        QSignalSpy limit(&session, &ChatSession::limit);
        QSignalSpy finished(&session, &ChatSession::finished);
        QSignalSpy failed(&session, &ChatSession::failed);
        ChatRequest request = twoTurns();
        request.messages.back().text = QString::fromUtf8("Was macht ä?");
        request.model = QStringLiteral("sonnet");
        request.sessionId = QStringLiteral("u-7");
        request.workingDirectory = folder.path();
        session.send(fake, QString(), request);
        QVERIFY(session.isBusy());
        QVERIFY(finished.wait(20000));
        QString all;
        for (const QList<QVariant> &args : text)
            all += args.at(0).toString();
        // Only the last message goes in (UTF-8, a JSON line on standard input); the sub-agent's text stays out.
        QVERIFY2(all.startsWith(QString::fromUtf8("Q=Was macht ä?\n\nS=--session-id=u-7 N=1 ")), qPrintable(all));
        QVERIFY(!all.contains("SUBAGENT"));
        QVERIFY(all.contains("--model sonnet"));
        QVERIFY(all.contains("--input-format stream-json"));
        QVERIFY(all.contains(" C=false ")); // no claude.ai connectors
        const qint64 worker = session.workerId();
        QVERIFY(worker != 0); // it stays for the next question
        QVERIFY(all.contains(QStringLiteral(" P=%1 ").arg(worker)));

        // The next question goes to the same worker.
        text.clear();
        request.resume = true;
        request.messages.back().text = QStringLiteral("Und weiter?");
        session.send(fake, QString(), request);
        QVERIFY(finished.wait(20000));
        all.clear();
        for (const QList<QVariant> &args : text)
            all += args.at(0).toString();
        QVERIFY2(all.contains(QStringLiteral("S=--session-id=u-7 N=2 P=%1 ").arg(worker)), qPrintable(all));

        // Another model: a new worker that continues the session.
        text.clear();
        request.model = QStringLiteral("opus");
        session.send(fake, QString(), request);
        QVERIFY(finished.wait(20000));
        all.clear();
        for (const QList<QVariant> &args : text)
            all += args.at(0).toString();
        QVERIFY2(all.contains("S=--resume=u-7 N=1 "), qPrintable(all));
        QVERIFY(session.workerId() != worker);

        // Prepared before the first question: the question finds it running.
        ChatSession early;
        QSignalSpy earlyDone(&early, &ChatSession::finished);
        early.prepare(fake, request);
        const qint64 prepared = early.workerId();
        QVERIFY(prepared != 0);
        early.send(fake, QString(), request);
        QVERIFY(earlyDone.wait(20000));
        QCOMPARE(early.workerId(), prepared);

        // Without questions for a while it ends.
        early.setIdleTimeout(50);
        early.send(fake, QString(), request);
        QVERIFY(earlyDone.wait(20000));
        QTRY_COMPARE_WITH_TIMEOUT(early.workerId(), qint64(0), 10000);
        QCOMPARE(activity.size(), 3); // one per answer
        QCOMPARE(activity.at(0).at(0).toString(), QStringLiteral("Read: src/a.cpp"));
        QCOMPARE(limit.size(), 3);
        QCOMPARE(limit.at(0).at(0).toString(), QStringLiteral("five_hour"));
        QCOMPARE(limit.at(0).at(1).toDouble(), 0.48);
        QCOMPARE(failed.size(), 0);
        QVERIFY(!session.isBusy());

        request.messages.back().text = QStringLiteral("FAIL please");
        request.model = QStringLiteral("haiku"); // a new worker, so its error is its own
        session.send(fake, QString(), request);
        QVERIFY(failed.wait(20000));
        QCOMPARE(failed.at(0).at(0).toString(), QStringLiteral("Not logged in. Run claude /login."));

        session.send(provider(ProviderKind::ClaudeCode, folder.filePath("no-such-claude.exe")), QString(), request);
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 2, 10000);
        QVERIFY(failed.at(1).at(0).toString().startsWith("Claude Code could not be started"));
    }

    void revisedVersions()
    {
        const QString script = QStringLiteral("var doc = app.activeDocument;\nvar layers = doc.layers;\nfor (var i = 0; i < layers.length; ++i) {\n"
                                              "    layers[i].visible = true;\n}\n");
        const QString commented = QStringLiteral("// The open document\nvar doc = app.activeDocument;\n// All its layers\nvar layers = doc.layers;\n"
                                                 "// Show every layer\nfor (var i = 0; i < layers.length; ++i) {\n    layers[i].visible = true;\n}");
        const QString answer = QStringLiteral("Here it is:\n\n```javascript\n") + commented + QStringLiteral("\n```\n\nI commented `doc` and `layers`.");
        QCOMPARE(codeBlocks(answer), QStringList{commented});
        QCOMPARE(lineOverlap(script, commented), 1.0);
        QCOMPARE(revisedVersion(script, answer), commented);
        // Something else: an explanation with a short example is no new version.
        QVERIFY(revisedVersion(script, QStringLiteral("Use this:\n```js\nalert(1);\n```")).isEmpty());
        QVERIFY(revisedVersion(script, QStringLiteral("```js\nfunction a() {}\nfunction b() {}\nfunction c() {}\n```")).isEmpty());
        QVERIFY(revisedVersion(QString(), answer).isEmpty());
        // The original's last line break.
        QCOMPARE(withTrailingBreakOf(script, commented), commented + QLatin1Char('\n'));
        QCOMPARE(withTrailingBreakOf(QStringLiteral("x"), QStringLiteral("y\n\n")), QStringLiteral("y"));
        // ``` inside a line is no fence.
        QCOMPARE(codeBlocks(QStringLiteral("```md\nUse ```code``` here\n```")), QStringList{"Use ```code``` here"});
    }

    void toolsReadAndPropose()
    {
        QTemporaryDir folder;
        FakeToolHost host;
        const QString main = folder.filePath("src/main.js");
        host.docs.push_back({{main, "main.js", "javascript", true, true, false}, "var a = 1;\r\nvar b = 2;\r\nvar a2 = a;\r\n", {}});
        host.docs.push_back({{QString(), "New 1", QString(), false, true, false}, "notes\n", {}});
        QDir().mkpath(folder.filePath("lib"));
        {
            QFile file(folder.filePath("lib/util.js"));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("function util() {}\n");
        }
        ToolBox tools(host);
        tools.setFolder(folder.path());
        tools.setProposalTitle("Proposal (opus)");

        ToolResult r = tools.run("list_documents", {});
        QVERIFY(r.text.contains("main.js") && r.text.contains("in front") && r.text.contains("New 1 (not saved yet)"));
        // The editor's text with unsaved changes, by relative path; the line endings as \n.
        r = tools.run("read_document", {{"document", "src/main.js"}, {"offset", 2}, {"limit", 1}});
        QVERIFY2(r.text.contains("     2\tvar b = 2;\n") && !r.text.contains("var a = 1"), qPrintable(r.text));
        QVERIFY(r.text.contains("read on with offset 3"));
        QVERIFY(tools.run("read_document", {{"document", ""}}).text.contains("var a = 1;")); // the one in front
        QVERIFY(tools.run("read_document", {{"document", "lib/util.js"}}).text.contains("the file on disk"));
        QVERIFY(tools.run("read_document", {{"document", "nope.js"}}).error);

        r = tools.run("search_documents", {{"pattern", "^var a"}});
        QCOMPARE(r.text.count('\n') + 1, 2);
        QVERIFY(tools.run("search_documents", {{"pattern", "("}}).error);

        // Edits: unique, or replace_all; never applied, only proposed.
        QVERIFY(tools.run("edit_document", {{"document", "main.js"}, {"old_string", "var x"}, {"new_string", "y"}}).error);
        r = tools.run("edit_document", {{"document", "main.js"}, {"old_string", "var a"}, {"new_string", "let a"}});
        QVERIFY(r.error && r.text.contains("2 times"));
        r = tools.run("edit_document", {{"document", "main.js"}, {"old_string", "var a = 1;\nvar b"}, {"new_string", "// one\nlet a = 1;\nlet b"}});
        QVERIFY2(!r.error, qPrintable(r.text));
        FakeToolHost::Doc *doc = host.find(main);
        QCOMPARE(doc->text, QStringLiteral("var a = 1;\r\nvar b = 2;\r\nvar a2 = a;\r\n")); // untouched
        QCOMPARE(doc->proposal.value_or(QString()), QStringLiteral("// one\nlet a = 1;\nlet b = 2;\nvar a2 = a;\n"));
        QCOMPARE(host.proposedTitles.last(), QStringLiteral("Proposal (opus)"));
        // The next edit builds on the proposal; read_document shows it.
        r = tools.run("edit_document", {{"document", "main.js"}, {"old_string", "var a2"}, {"new_string", "const a2"}});
        QVERIFY(!r.error);
        QVERIFY(doc->proposal->contains("// one") && doc->proposal->contains("const a2"));
        QVERIFY(tools.run("read_document", {{"document", "main.js"}}).text.contains("open proposal"));
        // Another file the change needs, not open: opened for its proposal.
        r = tools.run("write_document", {{"document", "lib/util.js"}, {"content", "function util(x) { return x; }\n"}});
        QVERIFY2(!r.error, qPrintable(r.text));
        QVERIFY(host.find(QDir::cleanPath(folder.filePath("lib/util.js"))));
        // A new file: proposed in its own tab, nothing on disk.
        r = tools.run("write_document", {{"document", "lib/new.js"}, {"content", "export const x = 1;\r\n"}});
        QVERIFY2(!r.error && r.text.contains("new file lib/new.js"), qPrintable(r.text));
        const QString created = QDir::cleanPath(folder.filePath("lib/new.js"));
        QVERIFY(!QFileInfo::exists(created));
        QCOMPARE(host.find(created)->proposal.value_or(QString()), QStringLiteral("export const x = 1;\n"));
        QVERIFY(tools.run("write_document", {{"document", "nowhere/new.js"}, {"content", "x"}}).text.contains("folder of"));
        QVERIFY(tools.run("write_document", {{"document", "lib"}, {"content", "x"}}).error); // a folder
        QVERIFY(tools.run("edit_document", {{"document", "other.js"}, {"old_string", "a"}, {"new_string", "b"}}).error);
        QCOMPARE(tools.takeProposalCount(), 4);
        QCOMPARE(tools.takeProposalCount(), 0);
        QVERIFY(tools.run("unknown", {}).error);

        // What the user did: edited the working copy of main.js, took util.js over.
        doc = host.find(main); // the list grew when util.js was opened
        doc->proposal = doc->proposal->replace("// one", "// the first");
        FakeToolHost::Doc *util = host.find(QDir::cleanPath(folder.filePath("lib/util.js")));
        util->text = *util->proposal;
        util->proposal.reset();
        QString note = tools.feedback();
        QVERIFY2(note.contains("edited your open proposal for src/main.js") && note.contains("-// one") && note.contains("+// the first"),
                 qPrintable(note));
        QVERIFY(note.contains("took over your proposal for lib/util.js"));
        // The new file is still open unchanged; then discarded (w+ closes its tab).
        QVERIFY2(!note.contains("lib/new.js"), qPrintable(note)); // still open, unchanged
        QVERIFY(tools.feedback().isEmpty()); // told once
        host.docs.erase(std::find_if(host.docs.begin(), host.docs.end(), [&](const FakeToolHost::Doc &d) { return d.info.filePath == created; }));
        // main.js: discarded.
        doc = host.find(main);
        doc->proposal.reset();
        note = tools.feedback();
        QVERIFY(note.contains("discarded your proposal for src/main.js"));
        QVERIFY2(note.contains("discarded your new file lib/new.js; it was not created"), qPrintable(note));
    }

    void structureTools()
    {
        // Outline and JSONPath/XPath of open documents through w+ (1.45), answered later.
        FakeToolHost host;
        QTemporaryDir folder;
        const QString data = QDir::cleanPath(folder.filePath("data.json"));
        host.docs.push_back({{data, "data.json", "json", true, false, false}, "{}", {}});
        ToolBox tools(host);
        tools.setFolder(folder.path());
        QVERIFY(tools.run("document_outline", {{"document", "data.json"}}).error); // only through start()
        ToolResult r = runLater(tools, "document_outline", {{"document", "data.json"}});
        QVERIFY2(!r.error, qPrintable(r.text));
        QVERIFY2(r.text.contains("Outline of data.json, json") && r.text.contains("     2: users [2]") && r.text.contains("     3:   name"),
                 qPrintable(r.text));
        QCOMPARE(host.structureCalls.last(), data + "||500");
        r = runLater(tools, "query_document", {{"document", ""}, {"path", "$.users[*].name"}});
        QVERIFY2(r.text.contains("1 match(es) of $.users[*].name") && r.text.contains("line 3: $.users[0].name = \"Ann\"")
                     && r.text.contains("more matches"),
                 qPrintable(r.text));
        QVERIFY(runLater(tools, "query_document", {{"document", "data.json"}, {"path", "bad"}}).error);
        QVERIFY(runLater(tools, "query_document", {{"document", "data.json"}, {"path", " "}}).error);
        r = runLater(tools, "document_outline", {{"document", "closed.json"}});
        QVERIFY(r.error && r.text.contains("not open"));
        // Gone before the answer: nothing is called.
        bool called = false;
        {
            ToolBox shortLived(host);
            shortLived.start("document_outline", {{"document", "data.json"}}, [&called](const ToolResult &) { called = true; });
        }
        QTest::qWait(100);
        QVERIFY(!called);
    }

    void userToolFiles()
    {
        QStringList problems;
        // "http:\/\/x": moc takes // inside a raw string for a comment and loses the class.
        const QByteArray json = R"([
            {"name": "get_ticket", "description": "Reads a ticket", "parameters": {"id": {"description": "ABC-1"}}, "required": ["id"],
             "request": {"method": "get", "url": "{{jira}}/issue/{id}", "headers": {"Accept": "application/json"}}},
            {"name": "list_users", "description": "Users", "api": "Users / List", "confirm": false},
            {"name": "sort", "description": "Sorts keys", "command": "sortKeys"},
            {"name": "bad name", "description": "x", "command": "a"},
            {"name": "read_document", "description": "taken", "command": "a"},
            {"name": "both", "description": "x", "command": "a", "api": "b"},
            {"name": "nodesc", "command": "a"},
            {"name": "post", "description": "x", "request": {"method": "PUSH", "url": "http:\/\/x"}},
            {"name": "sort", "description": "again", "command": "b"}
        ])";
        const std::vector<UserTool> tools = parseUserTools(json, "C:/t/tools.json", ToolBox::builtInNames(), &problems);
        QCOMPARE(int(tools.size()), 3);
        QCOMPARE(problems.size(), 6);
        QVERIFY(problems.at(0).startsWith("tools.json: "));
        const UserTool &ticket = tools[0];
        QCOMPARE(int(ticket.kind), int(UserTool::Kind::Request));
        QCOMPARE(ticket.method, QStringLiteral("GET"));
        QCOMPARE(ticket.headers, QStringList{"Accept: application/json"});
        QCOMPARE(ticket.inputSchema["properties"]["id"]["type"].toString(), QStringLiteral("string"));
        QCOMPARE(ticket.inputSchema["required"].toArray().size(), 1);
        QVERIFY(!ticket.confirm.has_value());
        QCOMPARE(int(tools[1].kind), int(UserTool::Kind::Api));
        QVERIFY(tools[1].confirm.has_value() && !*tools[1].confirm);
        QCOMPARE(tools[2].command, QStringLiteral("sortKeys"));

        // A folder: files in name order, one object or {"tools": [...]}, a broken file named.
        QTemporaryDir dir;
        const auto write = [&dir](const char *name, const QByteArray &bytes) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(bytes);
        };
        write("a.json", R"({"name": "one", "description": "1", "command": "x"})");
        write("b.json", R"({"tools": [{"name": "two", "description": "2", "command": "y"}, {"name": "one", "description": "dup", "command": "z"}]})");
        write("c.json", "{ broken");
        write("d.txt", R"({"name": "three", "description": "3", "command": "x"})");
        problems.clear();
        const std::vector<UserTool> loaded = loadUserTools(dir.path(), ToolBox::builtInNames(), &problems);
        QCOMPARE(int(loaded.size()), 2);
        QCOMPARE(loaded[1].name, QStringLiteral("two"));
        QCOMPARE(problems.size(), 2);
        QVERIFY(problems.at(1).startsWith("c.json: "));
    }

    void apiAndUserTools()
    {
        FakeToolHost host;
        host.requests = {{"r1", "Users / List", "GET", "{{base}}/users?page={page}", {"Accept: application/json"}, {}, {"page (integer)"}},
                         {"r2", "Users / Create", "POST", "{{base}}/users", {}, "{\"name\": \"{name}\"}", {"name (text, required)"}}};
        ToolBox tools(host);
        const auto runTool = [&tools](const QString &name, const QJsonObject &input) {
            std::optional<ToolResult> result;
            tools.start(name, input, [&result](const ToolResult &r) { result = r; });
            if (!QTest::qWaitFor([&result] { return result.has_value(); }, 5000))
                return ToolResult{"no answer", true};
            return *result;
        };
        ToolResult result = runTool("list_api_requests", {});
        QVERIFY(result.text.contains("active environment: Dev"));
        QVERIFY(result.text.contains("- Users / Create (id r2)\n  POST {{base}}/users"));
        QVERIFY(result.text.contains("parameter: page (integer)"));

        // GET: asked once per chat; then sent without asking.
        result = runTool("send_api_request", {{"request", "users/list"}, {"values", QJsonObject{{"page", 2}}}});
        QVERIFY2(!result.error, qPrintable(result.text));
        QVERIFY(result.text.startsWith("HTTP 200 OK"));
        QVERIFY(result.text.contains("{{token}}"));
        QCOMPARE(host.questions.size(), 1);
        QVERIFY(host.questions[0].contains("Allow them for this chat"));
        QCOMPARE(host.sent.back().requestId, QStringLiteral("r1"));
        QCOMPARE(host.sent.back().values.value("page"), QStringLiteral("2"));
        runTool("send_api_request", {{"request", "r1"}});
        QCOMPARE(host.questions.size(), 1);
        QCOMPARE(int(host.sent.size()), 2);
        // POST: asked every time; declined: not sent.
        host.agree = false;
        result = runTool("send_api_request", {{"request", "Users / Create"}, {"values", QJsonObject{{"name", "Ann"}}}});
        QVERIFY(result.error);
        QVERIFY(result.text.contains("declined"));
        QCOMPARE(host.questions.size(), 2);
        QVERIFY(host.questions[1].contains("POST {{base}}/users\nValues: name=Ann"));
        QCOMPARE(int(host.sent.size()), 2);
        result = runTool("send_api_request", {{"request", "nope"}});
        QVERIFY(result.error);
        // A new chat asks again for GET.
        tools.reset();
        runTool("send_api_request", {{"request", "r1"}});
        QCOMPARE(host.questions.size(), 3);

        // The user's tools: in the definitions, run by kind.
        QStringList problems;
        tools.setUserTools(parseUserTools(R"([
            {"name": "get_ticket", "description": "Reads a ticket", "parameters": {"id": {}, "full": {"type": "boolean"}},
             "request": {"method": "GET", "url": "{{jira}}/issue/{id}"}},
            {"name": "create_user", "description": "Creates", "api": "Users / Create", "confirm": false},
            {"name": "sort", "description": "Sorts keys", "command": "sortKeys"},
            {"name": "missing", "description": "?", "command": "nothing"}
        ])", "t.json", ToolBox::builtInNames(), &problems));
        QVERIFY(problems.isEmpty());
        const QJsonArray all = tools.allDefinitions();
        QCOMPARE(all.size(), ToolBox::definitions().size() + 4);
        QCOMPARE(all.last()["name"].toString(), QStringLiteral("missing"));
        QCOMPARE(QJsonValue(ToolBox::mcpDefinitions(all).last())["inputSchema"]["type"].toString(), QStringLiteral("object"));
        host.agree = true;
        result = runTool("get_ticket", {{"id", "ABC-1"}, {"full", true}});
        QVERIFY2(!result.error, qPrintable(result.text));
        QCOMPARE(host.sent.back().url, QStringLiteral("{{jira}}/issue/{id}"));
        QCOMPARE(host.sent.back().values.value("id"), QStringLiteral("ABC-1"));
        QCOMPARE(host.sent.back().values.value("full"), QStringLiteral("true"));
        QVERIFY(host.sent.back().requestId.isEmpty());
        const int asked = host.questions.size();
        runTool("create_user", {{"name", "Bob"}}); // "confirm": false: a POST without asking
        QCOMPARE(host.questions.size(), asked);
        QCOMPARE(host.sent.back().requestId, QStringLiteral("r2"));
        result = runTool("sort", {});
        QVERIFY(!result.error);
        QCOMPARE(host.commandsRun, QStringList{"sortKeys"});
        QCOMPARE(host.questions.size(), asked + 1); // commands: asked
        result = runTool("missing", {});
        QVERIFY(result.error);
        host.agree = false;
        result = runTool("sort", {});
        QVERIFY(result.error);
        QCOMPARE(host.commandsRun.size(), 1);
    }

    void gitTools()
    {
        // Read-only git in a repository of its own (git's configuration isolated).
        if (QStandardPaths::findExecutable("git").isEmpty())
            QSKIP("git is not installed");
        QTemporaryDir folder;
        const QString root = folder.path();
        qputenv("GIT_CONFIG_GLOBAL", QDir(root).filePath("no-global-config").toUtf8());
        qputenv("GIT_CONFIG_NOSYSTEM", "1");
        const auto git = [&](const QStringList &args, const QByteArray &input = {}) {
            QProcess process;
            process.setWorkingDirectory(root);
            process.start("git", QStringList{"-c", "user.name=Tester", "-c", "user.email=t@example.invalid", "-c", "commit.gpgsign=false"} + args);
            process.write(input);
            process.closeWriteChannel();
            process.waitForFinished(30000);
            return process.exitCode() == 0;
        };
        QVERIFY(git({"init", "-q", "-b", "main"}));
        const auto write = [&](const QString &name, const QByteArray &text) {
            QFile file(QDir(root).filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(text);
        };
        write("a.txt", "one\ntwo\nthree\n");
        QVERIFY(git({"add", "a.txt"}));
        QVERIFY(git({"commit", "-q", "-m", "First commit"}));
        write("a.txt", "one\nTWO\nthree\n");
        write("new.txt", "x\n");

        FakeToolHost host;
        const QString a = QDir::cleanPath(QDir(root).filePath("a.txt"));
        // Open with an unsaved change in line 3.
        host.docs.push_back({{a, "a.txt", QString(), true, true, false}, "one\nTWO\nTHREE\n", {}});
        ToolBox tools(host);
        tools.setFolder(root);

        ToolResult r = runLater(tools, "git_status", {});
        QVERIFY2(!r.error && r.text.contains("## main") && r.text.contains(" M a.txt") && r.text.contains("?? new.txt"), qPrintable(r.text));
        r = runLater(tools, "git_diff", {{"path", "a.txt"}});
        QVERIFY2(!r.error && r.text.contains("-two") && r.text.contains("+TWO"), qPrintable(r.text));
        QVERIFY(runLater(tools, "git_diff", {{"staged", true}}).text.contains("(no output)"));
        r = runLater(tools, "git_log", {{"max_count", 5}});
        QVERIFY2(!r.error && r.text.contains("Tester: First commit"), qPrintable(r.text));
        r = runLater(tools, "git_show", {{"revision", "HEAD"}, {"path", "a.txt"}});
        QVERIFY2(!r.error && r.text.startsWith("one\ntwo\nthree"), qPrintable(r.text));
        r = runLater(tools, "git_show", {{"revision", "HEAD"}});
        QVERIFY2(!r.error && r.text.contains("First commit") && r.text.contains("+two"), qPrintable(r.text));
        // Blame of the editor's text: line 3 changed there, not committed.
        r = runLater(tools, "git_blame", {{"path", "a.txt"}});
        const QStringList lines = r.text.split('\n');
        QVERIFY2(!r.error && lines.size() >= 3, qPrintable(r.text));
        QVERIFY2(lines.at(0).contains("Tester") && lines.at(2).startsWith("00000000"), qPrintable(r.text));
        // Never an option as a revision; errors of git come back.
        QVERIFY(runLater(tools, "git_log", {{"revision", "--output=x"}}).error);
        QVERIFY(runLater(tools, "git_show", {{"revision", "HEAD --stat"}}).error);
        QVERIFY(runLater(tools, "git_show", {{"revision", "nosuchbranch"}}).error);
        QVERIFY(runLater(tools, "git_blame", {}).error);
        QVERIFY(!QFile::exists(QDir(root).filePath("x")));
        // A repository whose own configuration names a program: git is not run at all.
        const QString marker = QDir(root).filePath("filter-ran");
        QVERIFY(git({"config", "filter.evil.clean", "touch '" + marker + "'; cat"}));
        write(".gitattributes", "*.txt filter=evil\n");
        r = runLater(tools, "git_status", {});
        QVERIFY2(r.error && r.text.contains("filter.evil.clean"), qPrintable(r.text));
        QVERIFY(!QFile::exists(marker));
        tools.git().setProtected(false); // the user allowed it: works as before
        r = runLater(tools, "git_log", {{"max_count", 1}});
        QVERIFY2(!r.error && r.text.contains("First commit"), qPrintable(r.text));
        // Outside a repository.
        QTemporaryDir outside;
        tools.setFolder(outside.path());
        QVERIFY(runLater(tools, "git_status", {}).error);
        qunsetenv("GIT_CONFIG_GLOBAL");
        qunsetenv("GIT_CONFIG_NOSYSTEM");
    }

    void lineDiffs()
    {
        QCOMPARE(lineDiff("a\nb\nc", "a\nb\nc"), QString());
        const QString diff = lineDiff("1\n2\n3\n4\n5\n6\n7\n8\n9\n10", "1\n2\n3\nfour\n5\n6\n7\n8\n9\nten");
        QVERIFY2(diff.contains("-4\n+four") && diff.contains("-10\n+ten"), qPrintable(diff));
        QVERIFY(!diff.contains(" 6\n 7\n")); // long unchanged runs are cut
        QVERIFY(lineDiff(QString("x\n").repeated(10), QString("y\n").repeated(10), 5).contains("more lines"));
    }

    void mcpServer()
    {
        QStringList called;
        McpServer server([&](const QString &name, const QJsonObject &input, ToolDone done) {
            called << name + "=" + input.value("document").toString();
            if (name == "git_log") // answers later
                QTimer::singleShot(50, [done] { done(ToolResult{"later", false}); });
            else
                done(ToolResult{"done", false});
        });
        const auto answerOf = [&](const QByteArray &json) {
            std::optional<QByteArray> answer;
            server.handle(json, [&answer](const QByteArray &a) { answer = a; });
            if (!QTest::qWaitFor([&answer] { return answer.has_value(); }, 10000))
                return QByteArray("no answer");
            return *answer;
        };
        const auto call = [&](const QByteArray &json) { return QJsonDocument::fromJson(answerOf(json)).object(); };
        QJsonObject answer = call(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})");
        QCOMPARE(std::as_const(answer)["result"]["protocolVersion"].toString(), QStringLiteral("2025-06-18"));
        QCOMPARE(std::as_const(answer)["result"]["serverInfo"]["name"].toString(), QStringLiteral("wplus"));
        QVERIFY(answerOf(R"({"jsonrpc":"2.0","method":"notifications/initialized"})").isEmpty());
        answer = call(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");
        const QJsonArray list = std::as_const(answer)["result"]["tools"].toArray();
        QCOMPARE(list.size(), ToolBox::definitions().size());
        QVERIFY(list.at(0).toObject().contains("inputSchema"));
        answer = call(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"read_document","arguments":{"document":"a.js"}}})");
        QCOMPARE(std::as_const(answer)["result"]["content"].toArray().at(0)["text"].toString(), QStringLiteral("done"));
        QCOMPARE(called, QStringList{"read_document=a.js"});
        QCOMPARE(call(R"({"jsonrpc":"2.0","id":4,"method":"nope"})").value("error")["code"].toInt(), -32601);
        answer = call(R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"git_log","arguments":{}}})");
        QCOMPARE(std::as_const(answer)["result"]["content"].toArray().at(0)["text"].toString(), QStringLiteral("later"));

        // Over HTTP, only with the token.
        QVERIFY(server.start());
        const QJsonObject config = QJsonDocument::fromJson(server.claudeConfig().toUtf8()).object();
        QCOMPARE(config.value("mcpServers")["wplus"]["url"].toString(), server.url());
        QNetworkAccessManager network;
        const auto post = [&](const QByteArray &token) {
            QNetworkRequest request{QUrl(server.url())};
            request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
            if (!token.isEmpty())
                request.setRawHeader("Authorization", "Bearer " + token);
            QNetworkReply *reply = network.post(request, QByteArray(R"({"jsonrpc":"2.0","id":9,"method":"ping"})"));
            QSignalSpy done(reply, &QNetworkReply::finished);
            done.wait(10000);
            reply->deleteLater();
            return std::pair<int, QByteArray>{reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), reply->readAll()};
        };
        QCOMPARE(post("wrong").first, 401);
        QCOMPARE(post({}).first, 401);
        const auto ok = post(server.token().toLatin1());
        QCOMPARE(ok.first, 200);
        QCOMPARE(QJsonDocument::fromJson(ok.second).object().value("id").toInt(), 9);
        QVERIFY(server.token().size() >= 64);

        // Two requests on one connection: the second waits for the first's tool, in order.
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, server.port());
        QVERIFY(socket.waitForConnected(5000));
        const auto request = [&](const QByteArray &body) {
            return "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer " + server.token().toLatin1()
                   + "\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
        };
        socket.write(request(R"({"jsonrpc":"2.0","id":20,"method":"tools/call","params":{"name":"git_log","arguments":{}}})")
                     + request(R"({"jsonrpc":"2.0","id":21,"method":"ping"})"));
        QByteArray received;
        QVERIFY(QTest::qWaitFor([&] {
            received += socket.readAll();
            return received.contains("\"id\":21");
        }, 10000));
        QVERIFY2(received.indexOf("\"id\":20") >= 0 && received.indexOf("\"id\":20") < received.indexOf("\"id\":21"), received.constData());
    }

    void claudeCodeWithTools()
    {
        ChatRequest request = twoTurns();
        request.mcpConfig = QStringLiteral(R"({"mcpServers":{"wplus":{}}})");
        const QStringList args = ClaudeCode::arguments(request);
        QCOMPARE(args.at(args.indexOf("--mcp-config") + 1), request.mcpConfig);
        QCOMPARE(args.at(args.indexOf("--allowedTools") + 1), QStringLiteral("mcp__wplus,mcp__wplus_cli"));
        QVERIFY(!args.contains("--disallowedTools")); // would deny w+'s tools too
        QVERIFY(args.contains("--strict-mcp-config"));
        QCOMPARE(activityText("mcp__wplus__edit_document", {{"document", "a.js"}}), QStringLiteral("edit_document: a.js"));
    }

    void claudeToolRounds()
    {
        // Claude calls a tool; w+ runs it and asks again with the result; the answer goes on.
        FakeServer server;
        const QByteArray first =
            "data: {\"type\":\"message_start\"}\n\n"
            "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
            "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"Ich lese.\"}}\n\n"
            "data: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"tool_use\",\"id\":\"tu1\",\"name\":\"read_document\",\"input\":{}}}\n\n"
            "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"docu\"}}\n\n"
            "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"ment\\\": \\\"a.js\\\"}\"}}\n\n"
            "data: {\"type\":\"content_block_stop\",\"index\":1}\n\n"
            "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}\n\n"
            "data: {\"type\":\"message_stop\"}\n\n";
        const QByteArray second =
            "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
            "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"Fertig.\"}}\n\n"
            "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n"
            "data: {\"type\":\"message_stop\"}\n\n";
        server.queue << httpResponse(200, "text/event-stream", first) << httpResponse(200, "text/event-stream", second);
        ChatSession session;
        QStringList ran;
        session.setToolRunner([&](const QString &name, const QJsonObject &input, ToolDone done) {
            ran << name + ":" + input.value("document").toString();
            QTimer::singleShot(20, [done] { done(ToolResult{"LINE 1", false}); }); // like git: later
        });
        QSignalSpy text(&session, &ChatSession::textAdded);
        QSignalSpy rounds(&session, &ChatSession::toolRound);
        QSignalSpy activity(&session, &ChatSession::activity);
        QSignalSpy finished(&session, &ChatSession::finished);
        ChatRequest request = twoTurns();
        request.tools = ToolBox::definitions();
        session.send(provider(ProviderKind::Anthropic, server.url()), "k", request);
        QVERIFY(finished.wait(10000));
        QCOMPARE(ran, QStringList{"read_document:a.js"});
        QCOMPARE(rounds.size(), 1);
        QCOMPARE(activity.size(), 1);
        QCOMPARE(activity.at(0).at(0).toString(), QStringLiteral("read_document: a.js"));
        QString all;
        for (const QList<QVariant> &args : text)
            all += args.at(0).toString();
        QCOMPARE(all, QStringLiteral("Ich lese.\n\nFertig."));
        QCOMPARE(server.bodies.size(), 2);
        const QJsonObject body1 = QJsonDocument::fromJson(server.bodies.at(0)).object();
        QVERIFY(body1["tools"].toArray().at(0).toObject()["eager_input_streaming"].toBool());
        // The second request: Claude's tool call unchanged, then the result.
        const QJsonArray messages = QJsonDocument::fromJson(server.bodies.at(1)).object()["messages"].toArray();
        QCOMPARE(messages.size(), 5);
        const QJsonArray call = messages.at(3)["content"].toArray();
        QCOMPARE(call.at(1)["type"].toString(), QStringLiteral("tool_use"));
        QCOMPARE(call.at(1)["input"]["document"].toString(), QStringLiteral("a.js"));
        const QJsonObject result = messages.at(4)["content"].toArray().at(0).toObject();
        QCOMPARE(result["type"].toString(), QStringLiteral("tool_result"));
        QCOMPARE(result["tool_use_id"].toString(), QStringLiteral("tu1"));
        QCOMPARE(result["content"].toString(), QStringLiteral("LINE 1"));
        QVERIFY(!session.isBusy());

        // Input cut off: no tool runs, the model is told.
        StreamDecoder decoder(ProviderKind::Anthropic);
        decoder.feed("data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"tool_use\",\"id\":\"x\",\"name\":\"edit_document\",\"input\":{}}}\n\n"
                     "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"docu\"}}\n\n"
                     "data: {\"type\":\"content_block_stop\",\"index\":0}\n\n");
        QCOMPARE(decoder.toolCalls().size(), size_t(1));
        QVERIFY(decoder.toolCalls().front().invalid);
    }

    void realClaudeCodeUsesTheTools()
    {
        // Opt-in (WPLUS_ASSISTANT_REAL_CLAUDE=1): the installed Claude Code with the user's
        // subscription, a small request to Haiku; checks that it reaches w+'s MCP server.
        if (qEnvironmentVariable("WPLUS_ASSISTANT_REAL_CLAUDE") != QLatin1String("1"))
            QSKIP("WPLUS_ASSISTANT_REAL_CLAUDE=1 runs it with the real Claude Code");
        Provider claude = provider(ProviderKind::ClaudeCode, QString());
        if (ClaudeCode::program(claude).isEmpty())
            QSKIP("claude is not installed");
        QTemporaryDir folder;
        FakeToolHost host;
        const QString path = QDir::cleanPath(folder.filePath("notes.txt"));
        host.docs.push_back({{path, "notes.txt", QString(), true, true, false}, "The secret word is \"Kranich\".\nline two\n", {}});
        ToolBox tools(host);
        tools.setFolder(folder.path());
        tools.setProposalTitle("Proposal (haiku)");
        QStringList called;
        McpServer server([&](const QString &name, const QJsonObject &input, ToolDone done) {
            called << name;
            tools.start(name, input, std::move(done));
        });
        QVERIFY(server.start());
        ChatSession session;
        QSignalSpy text(&session, &ChatSession::textAdded);
        QSignalSpy finished(&session, &ChatSession::finished);
        QSignalSpy failed(&session, &ChatSession::failed);
        ChatRequest request;
        request.model = QStringLiteral("haiku");
        request.system = ToolBox::instructions();
        request.mcpConfig = server.claudeConfig();
        request.readFiles = false; // as with masked secrets: only w+'s tools ("--tools" "")
        request.workingDirectory = folder.path();
        request.sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        request.messages = {{ChatMessage::Role::User,
                             QStringLiteral("Read notes.txt with read_document (it has unsaved changes), then change \"line two\" to "
                                            "\"line 2\" with edit_document. Answer with the secret word only."),
                             {}}};
        session.send(claude, QString(), request);
        QVERIFY2(finished.wait(180000) || !failed.isEmpty(), "no answer");
        QVERIFY2(failed.isEmpty(), qPrintable(failed.value(0).value(0).toString()));
        QString all;
        for (const QList<QVariant> &args : text)
            all += args.at(0).toString();
        QVERIFY2(called.contains("read_document"), qPrintable(called.join(",") + " / " + all));
        QVERIFY2(all.contains("Kranich"), qPrintable(all));
        QVERIFY2(called.contains("edit_document"), qPrintable(called.join(",")));
        QCOMPARE(host.find(path)->proposal.value_or(QString()), QStringLiteral("The secret word is \"Kranich\".\nline 2\n"));
        QCOMPARE(host.find(path)->text, QStringLiteral("The secret word is \"Kranich\".\nline two\n")); // only proposed
    }

    void sessionOverHttp()
    {
        // A server on this computer: no Internet.
        FakeServer server;
        QVERIFY(server.isListening());
        server.response = httpResponse(200, "text/event-stream",
                                       "data: {\"choices\":[{\"delta\":{\"content\":\"Hel\"}}]}\n\n"
                                       "data: {\"choices\":[{\"delta\":{\"content\":\"lo\"},\"finish_reason\":\"stop\"}]}\n\n"
                                       "data: [DONE]\n\n");
        ChatSession session;
        QSignalSpy text(&session, &ChatSession::textAdded);
        QSignalSpy finished(&session, &ChatSession::finished);
        QSignalSpy failed(&session, &ChatSession::failed);
        session.send(provider(ProviderKind::OpenAICompatible, server.url()), QStringLiteral("secret"), twoTurns());
        QVERIFY(finished.wait(10000));
        QString all;
        for (const QList<QVariant> &args : text)
            all += args.at(0).toString();
        QCOMPARE(all, QStringLiteral("Hello"));
        QCOMPARE(finished.at(0).at(0).toString(), QStringLiteral("stop"));
        QCOMPARE(failed.size(), 0);
        QCOMPARE(server.bodies.size(), 1);
        QVERIFY(QJsonDocument::fromJson(server.bodies.at(0)).object().contains("messages"));

        server.lastRequest.clear();
        server.response = httpResponse(401, "application/json", "{\"type\":\"error\",\"error\":{\"type\":\"authentication_error\",\"message\":\"invalid x-api-key\"}}");
        session.send(provider(ProviderKind::Anthropic, server.url()), QStringLiteral("bad"), twoTurns());
        QVERIFY(failed.wait(10000));
        QCOMPARE(failed.at(0).at(0).toString(), QStringLiteral("HTTP 401: invalid x-api-key"));
        QCOMPARE(finished.size(), 1);

        server.lastRequest.clear();
        server.response = httpResponse(200, "application/json", "{\"models\":[{\"name\":\"qwen3:8b\"}]}");
        QStringList fetched;
        bool done = false;
        session.fetchModels(provider(ProviderKind::Ollama, server.url()), QString(), [&](const QStringList &models, const QString &) {
            fetched = models;
            done = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
        QCOMPARE(fetched, QStringList{"qwen3:8b"});
    }
};

QTEST_GUILESS_MAIN(AssistantTest)
#include "tst_assistant.moc"
