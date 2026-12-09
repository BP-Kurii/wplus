#include "McpServer.h"

#include <QJsonDocument>
#include <QPointer>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>

namespace assistant {

namespace {

constexpr qsizetype kMaxRequest = 32 << 20;

QJsonObject error(const QJsonValue &id, int code, const QString &message)
{
    return {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
            {QStringLiteral("id"), id},
            {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}}}};
}

QJsonObject result(const QJsonValue &id, const QJsonObject &value)
{
    return {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("result"), value}};
}

} // namespace

McpServer::McpServer(Runner run, QObject *parent)
    : QObject(parent)
    , m_run(std::move(run))
{
    QByteArray random(32, Qt::Uninitialized);
    for (char &c : random)
        c = char(QRandomGenerator::system()->bounded(256));
    m_token = QString::fromLatin1(random.toHex());
}

McpServer::~McpServer() = default;

bool McpServer::start()
{
    if (m_server && m_server->isListening())
        return true;
    if (!m_server) {
        m_server = new QTcpServer(this);
        connect(m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = m_server->nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
                connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                    m_buffers.remove(socket);
                    m_waiting.remove(socket);
                    socket->deleteLater();
                });
            }
        });
    }
    return m_server->listen(QHostAddress::LocalHost);
}

bool McpServer::isListening() const
{
    return m_server && m_server->isListening();
}

quint16 McpServer::port() const
{
    return m_server ? m_server->serverPort() : 0;
}

QString McpServer::url() const
{
    return QStringLiteral("http://127.0.0.1:%1/mcp").arg(port());
}

QString McpServer::claudeConfig() const
{
    const QJsonObject server{{QStringLiteral("type"), QStringLiteral("http")},
                             {QStringLiteral("url"), url()},
                             {QStringLiteral("headers"), QJsonObject{{QStringLiteral("Authorization"), QStringLiteral("Bearer ") + m_token}}}};
    return QString::fromUtf8(
        QJsonDocument(QJsonObject{{QStringLiteral("mcpServers"), QJsonObject{{QStringLiteral("wplus"), server}}}}).toJson(QJsonDocument::Compact));
}

void McpServer::read(QTcpSocket *socket)
{
    QByteArray &buffer = m_buffers[socket];
    buffer += socket->readAll();
    // One request after another on the same connection (keep-alive); the next one after the
    // answer to the one before.
    while (!m_waiting.contains(socket)) {
        const qsizetype headEnd = buffer.indexOf("\r\n\r\n");
        if (headEnd < 0) {
            if (buffer.size() > 64 * 1024)
                socket->abort();
            return;
        }
        const QList<QByteArray> lines = buffer.left(headEnd).split('\n');
        const QList<QByteArray> start = lines.value(0).trimmed().split(' ');
        QHash<QByteArray, QByteArray> headers;
        for (qsizetype i = 1; i < lines.size(); ++i) {
            const qsizetype colon = lines.at(i).indexOf(':');
            if (colon > 0)
                headers.insert(lines.at(i).left(colon).trimmed().toLower(), lines.at(i).mid(colon + 1).trimmed());
        }
        const qsizetype length = headers.value("content-length", "0").toLongLong();
        if (length < 0 || length > kMaxRequest) {
            socket->abort();
            return;
        }
        if (buffer.size() < headEnd + 4 + length)
            return; // the rest of the body is still coming
        const QByteArray body = buffer.mid(headEnd + 4, length);
        buffer.remove(0, headEnd + 4 + length);
        const QByteArray method = start.value(0);
        const QByteArray path = start.value(1);
        if (headers.value("authorization") != "Bearer " + m_token.toLatin1()) {
            reply(socket, 401, "application/json", R"({"error":"unauthorized"})");
            continue;
        }
        if (!path.startsWith("/mcp")) {
            reply(socket, 404, "application/json", R"({"error":"not found"})");
            continue;
        }
        if (method == "DELETE") { // the client ends its session
            reply(socket, 200, "application/json", {});
            continue;
        }
        if (method != "POST") { // no server-to-client stream
            reply(socket, 405, "application/json", {});
            continue;
        }
        m_waiting.insert(socket);
        handle(body, [this, guard = QPointer<QTcpSocket>(socket)](const QByteArray &answer) {
            QTcpSocket *socket = guard.data();
            if (!socket || !m_waiting.contains(socket))
                return; // gone meanwhile
            m_waiting.remove(socket);
            if (answer.isEmpty())
                reply(socket, 202, "application/json", {});
            else
                reply(socket, 200, "application/json", answer);
            // Requests that came meanwhile (later, not inside the answer of a tool).
            QMetaObject::invokeMethod(this, [this, guard] {
                if (guard)
                    read(guard);
            }, Qt::QueuedConnection);
        });
        return;
    }
}

void McpServer::reply(QTcpSocket *socket, int status, const QByteArray &type, const QByteArray &body)
{
    const QByteArray reason = status == 200 ? "OK" : status == 202 ? "Accepted" : status == 401 ? "Unauthorized" : status == 404 ? "Not Found"
                                                                                                                                  : "Method Not Allowed";
    QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason + "\r\n";
    if (!body.isEmpty())
        head += "Content-Type: " + type + "\r\n";
    head += "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n";
    socket->write(head + body);
}

void McpServer::handle(const QByteArray &body, std::function<void(const QByteArray &)> done)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return done(QJsonDocument(error(QJsonValue::Null, -32700, QStringLiteral("Parse error"))).toJson(QJsonDocument::Compact));
    const QJsonObject request = document.object();
    if (!request.contains(QStringLiteral("id")))
        return done({}); // a notification ("notifications/initialized")
    const QJsonValue id = request.value(QStringLiteral("id"));
    const QString method = request.value(QStringLiteral("method")).toString();
    const QJsonObject params = request.value(QStringLiteral("params")).toObject();
    QJsonObject answer;
    if (method == QLatin1String("initialize")) {
        const QString version = params.value(QStringLiteral("protocolVersion")).toString(QStringLiteral("2025-06-18"));
        answer = result(id, {{QStringLiteral("protocolVersion"), version},
                             {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("tools"), QJsonObject{}}}},
                             {QStringLiteral("serverInfo"), QJsonObject{{QStringLiteral("name"), QStringLiteral("wplus")},
                                                                        {QStringLiteral("version"), QStringLiteral("1.0")}}},
                             {QStringLiteral("instructions"), ToolBox::instructions()}});
    } else if (method == QLatin1String("ping")) {
        answer = result(id, {});
    } else if (method == QLatin1String("tools/list")) {
        answer = result(id, {{QStringLiteral("tools"), ToolBox::mcpDefinitions(m_definitions ? m_definitions() : ToolBox::definitions())}});
    } else if (method == QLatin1String("tools/call")) {
        const QString name = params.value(QStringLiteral("name")).toString();
        emit toolCalled(name);
        m_run(name, params.value(QStringLiteral("arguments")).toObject(), [id, done = std::move(done)](const ToolResult &outcome) {
            const QJsonObject answer = result(id, {{QStringLiteral("content"),
                                                    QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                                                           {QStringLiteral("text"), outcome.text}}}},
                                                   {QStringLiteral("isError"), outcome.error}});
            done(QJsonDocument(answer).toJson(QJsonDocument::Compact));
        });
        return;
    } else {
        answer = error(id, -32601, QStringLiteral("Method not found: %1").arg(method));
    }
    done(QJsonDocument(answer).toJson(QJsonDocument::Compact));
}

} // namespace assistant
