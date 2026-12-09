#include "ChatSession.h"

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>

namespace assistant {

ChatSession::ChatSession(QObject *parent)
    : QObject(parent)
    , m_network(new QNetworkAccessManager(this))
    , m_idle(new QTimer(this))
{
    m_idle->setSingleShot(true);
    m_idle->setInterval(10 * 60 * 1000);
    connect(m_idle, &QTimer::timeout, this, [this] {
        if (!m_turnActive)
            stopWorker(false);
    });
}

ChatSession::~ChatSession()
{
    if (QNetworkReply *reply = m_reply)
        reply->abort();
    if (QProcess *process = m_worker) {
        process->disconnect(this);
        process->closeWriteChannel(); // Claude Code ends at the end of its input
        if (!process->waitForFinished(1500))
            process->kill();
        process->waitForFinished(1000);
    }
}

void ChatSession::setIdleTimeout(int milliseconds)
{
    m_idle->setInterval(milliseconds);
}

qint64 ChatSession::workerId() const
{
    return m_worker && m_worker->state() != QProcess::NotRunning ? m_worker->processId() : 0;
}

void ChatSession::send(const Provider &provider, const QString &key, const ChatRequest &request)
{
    cancel(); // only a running answer; an idle Claude Code worker stays
    if (provider.kind == ProviderKind::ClaudeCode) {
        run(provider, request);
        return;
    }
    m_provider = provider;
    m_key = key;
    m_request = request;
    m_rounds = 0;
    if (m_withoutTools.contains(provider.id + QLatin1Char('/') + request.model))
        m_request.tools = {};
    post();
}

void ChatSession::post()
{
    const HttpCall call = Protocol::chat(m_provider, m_key, m_request);
    m_decoder = std::make_unique<StreamDecoder>(m_provider.kind);
    m_errorBody.clear();
    m_reported = false;
    m_text.clear();
    QNetworkReply *reply = m_network->sendCustomRequest(call.request, call.verb, call.body);
    m_reply = reply;
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        if (reply != m_reply)
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 400) {
            m_errorBody += reply->readAll();
            return;
        }
        handle(m_decoder->feed(reply->readAll()));
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply != m_reply)
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 400) {
            m_errorBody += reply->readAll();
            m_reply = nullptr;
            const QString message = Protocol::errorText(m_errorBody);
            // A local model without tool support (Ollama: "... does not support tools"): again
            // without them.
            const bool local = m_provider.kind == ProviderKind::Ollama || m_provider.kind == ProviderKind::OpenAICompatible;
            if (local && status == 400 && !m_request.tools.isEmpty() && message.contains(QLatin1String("tool"), Qt::CaseInsensitive)) {
                m_withoutTools.insert(m_provider.id + QLatin1Char('/') + m_request.model);
                m_request.tools = {};
                emit activity(tr("without w+'s tools: the model cannot use them"));
                post();
                return;
            }
            emit failed(QStringLiteral("HTTP %1: %2").arg(status).arg(message.isEmpty() ? reply->errorString() : message));
            return;
        }
        if (reply->error() != QNetworkReply::NoError && reply->error() != QNetworkReply::OperationCanceledError) {
            m_reply = nullptr;
            if (!m_reported) {
                m_reported = true;
                emit failed(reply->errorString());
            }
            return;
        }
        handle(m_decoder->feed(reply->readAll()));
        std::vector<StreamEvent> rest = m_decoder->finish();
        m_reply = nullptr;
        handle(rest);
    });
}

void ChatSession::cancel()
{
    ++m_generation; // tools still running give nothing back
    if (QNetworkReply *reply = m_reply) {
        m_reply = nullptr;
        reply->abort();
    }
    if (m_turnActive) {
        // A turn cannot be taken back: the worker goes, the next question continues the session.
        m_turnActive = false;
        m_reported = true;
        stopWorker(true);
    }
}

void ChatSession::stopWorker(bool now)
{
    QProcess *process = m_worker;
    m_worker = nullptr;
    m_workerKey.clear();
    m_idle->stop();
    if (!process)
        return;
    process->disconnect(this);
    connect(process, &QProcess::finished, process, &QObject::deleteLater);
    if (now || process->state() != QProcess::Running) {
        process->kill();
        if (process->state() == QProcess::NotRunning)
            process->deleteLater();
        return;
    }
    process->closeWriteChannel(); // ends by itself; killed if it does not
    QTimer::singleShot(5000, process, [process] { process->kill(); });
}

QProcess *ChatSession::worker(const Provider &provider, const ChatRequest &request, QString *error)
{
    const QString program = ClaudeCode::program(provider);
    if (program.isEmpty()) {
        *error = tr("Claude Code (the program \"claude\") was not found. Install it, or give its path in the preferences.");
        return nullptr;
    }
    const QString folder = request.workingDirectory.isEmpty() ? QDir::homePath() : request.workingDirectory;
    const QString key = QStringList{program, folder, request.model, request.effort, request.system, request.sessionId,
                                   request.readFiles ? QStringLiteral("read") : QString()}.join(QChar(0));
    if (m_worker && m_workerKey == key && m_worker->state() != QProcess::NotRunning)
        return m_worker;
    stopWorker(false);
    auto *process = new QProcess(this);
    m_worker = process;
    m_workerKey = key;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    // w+ may have been started from a Claude Code terminal: this is a session of its own.
    environment.remove(QStringLiteral("CLAUDECODE"));
    environment.remove(QStringLiteral("CLAUDE_CODE_ENTRYPOINT"));
    // The claude.ai connectors (Gmail, Drive, ...) stay out of this session.
    environment.insert(QStringLiteral("ENABLE_CLAUDEAI_MCP_SERVERS"), QStringLiteral("false"));
    process->setProcessEnvironment(environment);
    process->setWorkingDirectory(folder);
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        const QByteArray bytes = process->readAllStandardOutput();
        if (process == m_worker && m_turnActive)
            handle(m_decoder->feed(bytes)); // between questions it says nothing that matters
    });
    connect(process, &QProcess::readyReadStandardError, this, [this, process] {
        if (process == m_worker)
            m_errorBody = (m_errorBody + process->readAllStandardError()).right(4000);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError failure) {
        if (failure == QProcess::FailedToStart)
            workerEnded(process, -1);
    });
    connect(process, &QProcess::finished, this, [this, process](int exitCode) { workerEnded(process, exitCode); });
    process->start(program, ClaudeCode::arguments(request) << QStringLiteral("--input-format") << QStringLiteral("stream-json"));
    return process;
}

void ChatSession::workerEnded(QProcess *process, int exitCode)
{
    process->deleteLater();
    if (process != m_worker)
        return;
    m_worker = nullptr;
    m_workerKey.clear();
    m_idle->stop();
    if (!m_turnActive)
        return; // ended between questions: the next one starts it again
    if (process->error() == QProcess::FailedToStart && process->state() == QProcess::NotRunning && exitCode == -1) {
        m_turnActive = false;
        if (!m_reported) {
            m_reported = true;
            emit failed(tr("Claude Code could not be started: %1").arg(process->errorString()));
        }
        return;
    }
    handle(m_decoder->feed(process->readAllStandardOutput()));
    m_errorBody += process->readAllStandardError();
    if (!m_turnActive || m_reported)
        return;
    m_turnActive = false;
    m_reported = true;
    const QString error = QString::fromUtf8(m_errorBody).trimmed();
    emit failed(error.isEmpty() ? tr("Claude Code ended with code %1").arg(exitCode) : error.right(600));
}

void ChatSession::prepare(const Provider &provider, const ChatRequest &request)
{
    if (m_turnActive || provider.kind != ProviderKind::ClaudeCode)
        return;
    QString error;
    if (worker(provider, request, &error))
        m_idle->start();
}

void ChatSession::run(const Provider &provider, const ChatRequest &request)
{
    m_decoder = std::make_unique<StreamDecoder>(ProviderKind::ClaudeCode);
    m_errorBody.clear();
    m_reported = false;
    // Active before the start: a program that cannot be started is reported while starting.
    m_turnActive = true;
    m_idle->stop();
    QString error;
    QProcess *process = worker(provider, request, &error);
    if (!process) {
        m_turnActive = false;
        m_reported = true;
        emit failed(error);
        return;
    }
    if (process != m_worker)
        return; // it failed to start (reported)
    // One JSON line per question on standard input: no length limit of the command line.
    const QString question = request.messages.empty() ? QString() : request.messages.back().text;
    const QJsonObject line{{QStringLiteral("type"), QStringLiteral("user")},
                           {QStringLiteral("message"), QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                                                                   {QStringLiteral("content"), question}}}};
    process->write(QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n');
}

namespace {

// The answer is complete: its reply is done with (the rest of it does not matter).
void dropReply(QPointer<QNetworkReply> &reply, QObject *receiver)
{
    if (QNetworkReply *done = reply) {
        reply = nullptr;
        done->disconnect(receiver);
        done->deleteLater();
    }
}

} // namespace

void ChatSession::handle(const std::vector<StreamEvent> &events)
{
    for (const StreamEvent &event : events) {
        if (m_reported)
            return;
        switch (event.type) {
        case StreamEvent::Type::Text:
            m_text += event.text;
            emit textAdded(event.text);
            break;
        case StreamEvent::Type::Thinking:
            emit thinking();
            break;
        case StreamEvent::Type::Activity:
            emit activity(event.text);
            break;
        case StreamEvent::Type::Limit:
            emit limit(event.text, event.value);
            break;
        case StreamEvent::Type::Done:
            if (event.stopReason == QLatin1String("tool_use") && runTools())
                return; // asked again with the tools' results
            m_reported = true;
            dropReply(m_reply, this);
            if (m_turnActive) {
                m_turnActive = false; // the worker waits for the next question
                m_idle->start();
            }
            emit finished(event.stopReason, m_decoder->anthropicContent());
            break;
        case StreamEvent::Type::Error:
            m_reported = true;
            dropReply(m_reply, this);
            if (m_turnActive) {
                m_turnActive = false;
                m_idle->start();
            }
            emit failed(event.text);
            break;
        }
    }
}

bool ChatSession::runTools()
{
    if (!m_runTool || m_provider.kind == ProviderKind::ClaudeCode || m_request.tools.isEmpty() || m_rounds >= 30)
        return false;
    const std::vector<ToolCall> calls = m_decoder->toolCalls();
    if (calls.empty())
        return false;
    ++m_rounds;
    const ChatMessage assistant{ChatMessage::Role::Assistant, m_text, m_decoder->anthropicContent()};
    // The reply that ended in tool calls is done; a new one asks again.
    if (QNetworkReply *reply = m_reply) {
        m_reply = nullptr;
        reply->disconnect(this);
        reply->deleteLater();
    }
    m_turnActive = true; // busy until it is asked again
    // The tools may answer later (git, the structure analysis): the results in the calls' order.
    struct Round
    {
        std::vector<ToolResult> results;
        int pending = 0;
    };
    auto round = std::make_shared<Round>();
    round->results.resize(calls.size());
    round->pending = int(calls.size());
    const quint64 generation = m_generation;
    const auto complete = [this, round, calls, assistant, generation](size_t index, const ToolResult &outcome) {
        round->results[index] = outcome;
        if (--round->pending > 0 || generation != m_generation || m_reported)
            return;
        QJsonArray results;
        for (size_t i = 0; i < calls.size(); ++i) {
            QJsonObject result{{QStringLiteral("type"), QStringLiteral("tool_result")},
                               {QStringLiteral("tool_use_id"), calls[i].id},
                               {QStringLiteral("content"), round->results[i].text}};
            if (round->results[i].error)
                result.insert(QStringLiteral("is_error"), true);
            results.append(result);
        }
        // Never inside the call that started the tools.
        QTimer::singleShot(0, this, [this, assistant, results, generation] {
            if (generation == m_generation && !m_reported)
                askWithResults(assistant, results);
        });
    };
    QPointer<ChatSession> self(this);
    for (size_t i = 0; i < calls.size(); ++i) {
        if (!self)
            return true;
        const ToolCall &call = calls[i];
        // Run through the runner even after a cut-off input: it says what was wrong.
        if (call.invalid)
            complete(i, {QStringLiteral("INVALID_JSON: the input of this call was not complete JSON. Call the tool again."), true});
        else
            m_runTool(call.name, call.input, [self, complete, i](const ToolResult &outcome) {
                if (self)
                    complete(i, outcome);
            });
    }
    return true;
}

void ChatSession::askWithResults(const ChatMessage &assistant, const QJsonArray &results)
{
    const ChatMessage user{ChatMessage::Role::User, QString(), results};
    m_request.messages.push_back(assistant);
    m_request.messages.push_back(user);
    emit toolRound(assistant, user);
    if (!m_text.isEmpty())
        emit textAdded(QStringLiteral("\n\n")); // the next part of the answer after a blank line
    post();
}

void ChatSession::fetchModels(const Provider &provider, const QString &key, std::function<void(const QStringList &, const QString &)> done)
{
    const HttpCall call = Protocol::models(provider, key);
    QNetworkReply *reply = m_network->get(call.request);
    const ProviderKind kind = provider.kind;
    connect(reply, &QNetworkReply::finished, this, [reply, kind, done = std::move(done)] {
        reply->deleteLater();
        const QByteArray body = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 400 || (status == 0 && reply->error() != QNetworkReply::NoError)) {
            const QString message = status >= 400 ? Protocol::errorText(body) : reply->errorString();
            done({}, status >= 400 ? QStringLiteral("HTTP %1: %2").arg(status).arg(message) : message);
            return;
        }
        const QStringList models = Protocol::parseModels(kind, body);
        done(models, models.isEmpty() ? QStringLiteral("no models") : QString());
    });
}

} // namespace assistant
