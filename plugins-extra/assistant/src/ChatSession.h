#pragma once

#include "Providers.h"
#include "Tools.h"

#include <QObject>
#include <QPointer>
#include <QSet>

#include <functional>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;
class QProcess;
class QTimer;

namespace assistant {

// Sends one chat request at a time and streams the answer. Claude Code runs as a worker: started
// with the first question (or prepare()), it stays and takes the next questions on its standard
// input; it is started again (continuing the session) when the model, effort, folder or system
// prompt change, after a stop, and after some minutes without questions.
class ChatSession : public QObject
{
    Q_OBJECT

public:
    explicit ChatSession(QObject *parent = nullptr);
    ~ChatSession() override;

    void send(const Provider &provider, const QString &key, const ChatRequest &request);
    void cancel();
    bool isBusy() const { return !m_reply.isNull() || m_turnActive; }
    // Claude Code: starts the worker for `request` before the first question (it takes a moment).
    void prepare(const Provider &provider, const ChatRequest &request);
    // The worker's process id while it runs (tests); 0 without one.
    qint64 workerId() const;
    // Ends the worker after this many milliseconds without a question (default 10 minutes).
    void setIdleTimeout(int milliseconds);
    // Runs the tools the model calls (then asks again with their results); `done` at once or
    // later. Not for Claude Code (it calls w+'s tools through the MCP server).
    using ToolRunner = std::function<void(const QString &name, const QJsonObject &input, ToolDone done)>;
    void setToolRunner(ToolRunner run) { m_runTool = std::move(run); }

    // The provider's models; `done` gets them, or an error text.
    void fetchModels(const Provider &provider, const QString &key, std::function<void(const QStringList &, const QString &)> done);

signals:
    void textAdded(const QString &text);
    void thinking();
    // Claude Code uses a tool ("Read: src/a.cpp").
    void activity(const QString &text);
    // Claude Code: how much of the subscription's limit `window` is used (0..1).
    // (Also activity(): "without tools: the model cannot use them".)
    void limit(const QString &window, double used);
    // Claude called tools: its message and the one with their results, for the conversation;
    // the answer goes on.
    void toolRound(const ChatMessage &assistant, const ChatMessage &results);
    // The whole answer is there. `anthropicContent`: Claude's blocks to send back next time.
    void finished(const QString &stopReason, const QJsonArray &anthropicContent);
    void failed(const QString &error);

private:
    void handle(const std::vector<StreamEvent> &events);
    void post(); // the HTTP request of m_request
    bool runTools(); // Claude's tool calls; true when it is asked again (once they finished)
    void askWithResults(const ChatMessage &assistant, const QJsonArray &results);
    void run(const Provider &provider, const ChatRequest &request); // Claude Code
    // The worker for `request`, started if needed; null (and `error`) when it cannot be.
    QProcess *worker(const Provider &provider, const ChatRequest &request, QString *error);
    void stopWorker(bool now);
    void workerEnded(QProcess *process, int exitCode);

    QNetworkAccessManager *m_network = nullptr;
    QPointer<QNetworkReply> m_reply;
    QPointer<QProcess> m_worker;
    QString m_workerKey;     // what it was started with (program, folder, model, ...)
    bool m_turnActive = false;
    QTimer *m_idle = nullptr;
    std::unique_ptr<StreamDecoder> m_decoder;
    QByteArray m_errorBody;
    bool m_reported = false;
    ToolRunner m_runTool;
    Provider m_provider; // the request going on (asked again after tool calls)
    QString m_key;
    ChatRequest m_request;
    QString m_text; // the answer's text so far in this round
    int m_rounds = 0;
    quint64 m_generation = 0; // a new question or a stop: tools still running are dropped
    // Local models that refused tools ("provider id/model"): asked without them from then on.
    QSet<QString> m_withoutTools;
};

} // namespace assistant
