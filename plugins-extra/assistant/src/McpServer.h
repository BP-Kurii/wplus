#pragma once

#include "Tools.h"

#include <QHash>
#include <QObject>
#include <QSet>

#include <functional>

class QTcpServer;
class QTcpSocket;

namespace assistant {

// w+'s tools for Claude Code: a Model Context Protocol server over HTTP (the
// "streamable HTTP" transport answered with plain JSON), only on 127.0.0.1, every request with
// a random token as its bearer. JSON-RPC: initialize, tools/list, tools/call, ping.
class McpServer : public QObject
{
    Q_OBJECT

public:
    // Runs a tool; `done` gets its result, at once or later (git, the structure analysis).
    using Runner = std::function<void(const QString &name, const QJsonObject &input, ToolDone done)>;
    explicit McpServer(Runner run, QObject *parent = nullptr);
    // The tools it lists (Claude's form; default: ToolBox::definitions()).
    void setDefinitions(std::function<QJsonArray()> definitions) { m_definitions = std::move(definitions); }
    ~McpServer() override;

    bool start(); // on a free port; false when it cannot listen
    bool isListening() const;
    quint16 port() const;
    QString url() const;   // http://127.0.0.1:<port>/mcp
    QString token() const { return m_token; }
    // For Claude Code's --mcp-config: {"mcpServers": {"wplus": {"type": "http", ...}}}.
    QString claudeConfig() const;

    // What a request gives back (JSON-RPC in, JSON-RPC out; empty: a notification), at once or
    // after its tool finished. The requests of one connection are answered in order.
    void handle(const QByteArray &body, std::function<void(const QByteArray &)> answer);

signals:
    void toolCalled(const QString &name);

private:
    void read(QTcpSocket *socket);
    void reply(QTcpSocket *socket, int status, const QByteArray &type, const QByteArray &body);

    Runner m_run;
    std::function<QJsonArray()> m_definitions;
    QTcpServer *m_server = nullptr;
    QString m_token;
    QHash<QTcpSocket *, QByteArray> m_buffers;
    QSet<QTcpSocket *> m_waiting; // a request of it runs; the next ones wait
};

} // namespace assistant
