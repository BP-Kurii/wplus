#include "SingleInstance.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <utility>
#include <QPointer>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace wplus {

namespace {

constexpr qint64 kMaxMessage = 4 * 1024 * 1024; // a few thousand paths

QString userName()
{
    const QString name = qEnvironmentVariable("USERNAME");
    return name.isEmpty() ? qEnvironmentVariable("USER") : name;
}

#ifdef Q_OS_WIN
// The user (SID) a process token runs as; empty when it cannot be read.
QByteArray tokenUser(HANDLE token)
{
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    QByteArray buffer(qsizetype(size), '\0');
    if (size == 0 || !GetTokenInformation(token, TokenUser, buffer.data(), size, &size))
        return {};
    const auto *user = reinterpret_cast<const TOKEN_USER *>(buffer.constData());
    const DWORD length = GetLengthSid(user->User.Sid);
    return QByteArray(static_cast<const char *>(user->User.Sid), qsizetype(length));
}

// Does the process at the other end of the pipe run as this user?
bool pipeServerIsThisUser(HANDLE pipe)
{
    ULONG pid = 0;
    if (!GetNamedPipeServerProcessId(pipe, &pid))
        return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return false;
    HANDLE theirs = nullptr;
    HANDLE ours = nullptr;
    QByteArray theirUser, ourUser;
    if (OpenProcessToken(process, TOKEN_QUERY, &theirs)) {
        theirUser = tokenUser(theirs);
        CloseHandle(theirs);
    }
    CloseHandle(process);
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &ours)) {
        ourUser = tokenUser(ours);
        CloseHandle(ours);
    }
    return !ourUser.isEmpty() && theirUser == ourUser;
}
#endif

// Connects to w+'s channel. Pipe names on Windows are the same for every user of the computer,
// so another user (a terminal server) could open the name first and receive files and commands
// meant for this user's w+: the other end must run as this user. On Unix the socket lies in the
// user's own runtime folder (defaultName), which nobody else can enter.
bool connectToOwn(QLocalSocket &socket, const QString &name, int timeoutMs)
{
    socket.connectToServer(name);
    if (!socket.waitForConnected(timeoutMs))
        return false;
#ifdef Q_OS_WIN
    if (!pipeServerIsThisUser(reinterpret_cast<HANDLE>(socket.socketDescriptor()))) {
        socket.abort();
        return false;
    }
#endif
    return true;
}

} // namespace

QString SingleInstance::defaultName(const QString &dataDirectory)
{
    // Short (Unix socket paths are limited) and the same for every start of this user and
    // data folder.
    const QString given = dataDirectory.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : dataDirectory;
    const QString folder = QDir::cleanPath(QDir(given).absolutePath()).toLower();
    const QByteArray key = (userName() + QLatin1Char('|') + folder).toUtf8();
    const QString name = QStringLiteral("wplus-") + QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex().left(16));
#ifdef Q_OS_WIN
    return name;
#else
    // A bare name puts the socket into /tmp, where another user could create it first; the
    // runtime folder (XDG_RUNTIME_DIR, else one Qt makes with 0700) belongs to this user alone.
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    return runtime.isEmpty() ? name : QDir(runtime).filePath(name);
#endif
}

SingleInstance::SingleInstance(const QString &name, QObject *parent)
    : QObject(parent)
    , m_name(name)
{
}

SingleInstance::~SingleInstance() = default;

QString SingleInstance::lockPath(const QString &name)
{
    // XDG_RUNTIME_DIR on Linux (only this user), the user's temp folder on Windows.
    QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (dir.isEmpty())
        dir = QDir::tempPath();
    return QDir(dir).filePath(name + QStringLiteral(".lock"));
}

SingleInstance::Role SingleInstance::claim(const QStringList &files, const QString &workingDirectory, int waitMs, bool readOnly)
{
    m_receiving = false;
    QElapsedTimer clock;
    clock.start();
    m_lock = std::make_unique<QLockFile>(lockPath(m_name));
    m_lock->setStaleLockTime(0); // held as long as the primary runs; a dead holder's lock is stale
    while (true) {
        // The answer may take a while: the primary reads it once its window is there.
        if (sendToRunning(files, workingDirectory, m_name, std::max(waitMs, 2000), readOnly))
            return Role::HandedOver;
        if (m_lock->tryLock(0)) {
            // The primary: listen before the (slow) window is made, so starts from now on find it.
            listen();
            return Role::Primary;
        }
        // Another start holds the lock and is about to listen.
        if (clock.elapsed() > waitMs)
            return Role::Primary; // it never answered: a window of our own rather than lost files
        QThread::msleep(30);
    }
}

void SingleInstance::setReceiving(bool on)
{
    m_receiving = on;
    if (!on)
        return;
    const std::vector<std::function<void()>> pending = std::exchange(m_pending, {});
    for (const std::function<void()> &action : pending)
        action();
}

void SingleInstance::deliver(std::function<void()> action)
{
    if (m_receiving)
        action();
    else
        m_pending.push_back(std::move(action));
}

std::optional<QJsonObject> SingleInstance::sendCommand(const QJsonObject &request, const QString &name, int timeoutMs,
                                                       bool *reached)
{
    if (reached)
        *reached = false;
    QLocalSocket socket;
    if (!connectToOwn(socket, name, 500))
        return std::nullopt;
    if (reached)
        *reached = true;
    socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    if (!socket.waitForBytesWritten(timeoutMs))
        return std::nullopt;
    QElapsedTimer clock;
    clock.start();
    while (!socket.canReadLine()) {
        const qint64 left = timeoutMs - clock.elapsed();
        if (left <= 0 || !socket.waitForReadyRead(int(left)))
            return std::nullopt;
    }
    const QJsonDocument answer = QJsonDocument::fromJson(socket.readLine());
    if (!answer.isObject())
        return QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("w+ gave no answer it could read.")}};
    return answer.object();
}

std::optional<QJsonObject> SingleInstance::streamCommand(const QJsonObject &request, const QString &name,
                                                          const std::function<void(const QJsonObject &event)> &onEvent, bool *reached)
{
    if (reached)
        *reached = false;
    QLocalSocket socket;
    if (!connectToOwn(socket, name, 500))
        return std::nullopt;
    if (reached)
        *reached = true;
    socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    socket.waitForBytesWritten(5000);
    while (true) {
        while (!socket.canReadLine()) {
            if (socket.state() != QLocalSocket::ConnectedState && !socket.bytesAvailable())
                return std::nullopt;
            socket.waitForReadyRead(1000);
        }
        const QJsonObject line = QJsonDocument::fromJson(socket.readLine()).object();
        if (line.contains(QStringLiteral("event"))) {
            onEvent(line);
            continue;
        }
        return line;
    }
}

bool SingleInstance::sendToRunning(const QStringList &files, const QString &workingDirectory, const QString &name,
                                   int timeoutMs, bool readOnly)
{
    QLocalSocket socket;
    if (!connectToOwn(socket, name, std::min(timeoutMs, 500)))
        return false; // nobody (of this user) listens: this start becomes the one
#ifdef Q_OS_WIN
    // The running w+ may then bring its window to the front (Windows only lets the process
    // the user just started do that).
    AllowSetForegroundWindow(ASFW_ANY);
#endif
    QJsonArray paths;
    const QDir base(workingDirectory);
    for (const QString &file : files)
        paths.append(QFileInfo(base, file).absoluteFilePath());
    QJsonObject message{{QStringLiteral("files"), paths}};
    if (readOnly)
        message.insert(QStringLiteral("readOnly"), true);
    socket.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    if (!socket.waitForBytesWritten(timeoutMs))
        return false;
    // The answer says the files were taken; without it this start opens them itself.
    while (!socket.canReadLine()) {
        if (!socket.waitForReadyRead(timeoutMs))
            return false;
    }
    return socket.readLine().trimmed() == "ok";
}

bool SingleInstance::listen()
{
    if (m_server)
        return m_server->isListening();
    // Another w+ that answers keeps the name. Needed on Windows, where a second server on
    // the same pipe name would be accepted.
    {
        QLocalSocket probe;
        if (connectToOwn(probe, m_name, 200))
            return false;
    }
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server->listen(m_name)) {
        // A socket file left by a crashed w+ (Unix): nobody answered, so it is stale.
        if (m_server->serverError() != QAbstractSocket::AddressInUseError)
            return false;
        QLocalServer::removeServer(m_name);
        if (!m_server->listen(m_name))
            return false;
    }
    connect(m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *client = m_server->nextPendingConnection()) {
            connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
            connect(client, &QLocalSocket::readyRead, this, [this, client] {
                if (client->bytesAvailable() > kMaxMessage) {
                    client->abort();
                    return;
                }
                if (!client->canReadLine())
                    return;
                const QJsonObject message = QJsonDocument::fromJson(client->readLine()).object();
                if (message.contains(QStringLiteral("command"))) {
                    // The command line: answered when the window has done it.
                    const QPointer<QLocalSocket> guard(client);
                    deliver([this, message, guard] {
                        const Reply reply = [guard](const QJsonObject &answer) {
                            if (!guard)
                                return; // the command line gave up waiting
                            guard->write(QJsonDocument(answer).toJson(QJsonDocument::Compact) + '\n');
                            guard->flush();
                        };
                        const Alive alive = [guard] { return guard && guard->state() == QLocalSocket::ConnectedState; };
                        if (m_commands)
                            m_commands(message, reply, alive);
                        else
                            reply({{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("This w+ takes no commands.")}});
                    });
                    return;
                }
                QStringList files;
                for (const QJsonValue &path : message.value(QStringLiteral("files")).toArray())
                    files << path.toString();
                const bool readOnly = message.value(QStringLiteral("readOnly")).toBool();
                client->write("ok\n");
                client->flush();
                deliver([this, files, readOnly] { emit filesReceived(files, readOnly); });
            });
        }
    });
    return true;
}

bool SingleInstance::isListening() const
{
    return m_server && m_server->isListening();
}

} // namespace wplus
