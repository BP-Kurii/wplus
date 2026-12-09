#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QLocalServer;
class QLockFile;

namespace wplus {

// One w+ per user: a second start hands its files to the running w+ through a local
// socket (a named pipe on Windows) and quits. The channel is only open to the same user (no
// network port: other users, other computers and web pages cannot reach it). The command line
// sends its commands the same way and waits for the answer.
class SingleInstance : public QObject
{
    Q_OBJECT

public:
    // Per user and data folder, so different users and portable copies stay apart.
    static QString defaultName(const QString &dataDirectory = {});

    explicit SingleInstance(const QString &name = defaultName(), QObject *parent = nullptr);
    ~SingleInstance() override;

    // Hands `files` (made absolute against `workingDirectory`) to the w+ listening on `name`.
    // True if it took them: this process can quit. False when none runs or it does not
    // answer within `timeoutMs`.
    static bool sendToRunning(const QStringList &files, const QString &workingDirectory,
                              const QString &name = defaultName(), int timeoutMs = 2000, bool readOnly = false);
    // A command of the command line: {"command": id, "args": {...}, "cwd": ...}. The
    // answer ({"ok": true, "result": ...} or {"ok": false, "error": ...}); nullopt when no w+
    // listens (`*reached` false) or it did not answer within `timeoutMs`.
    static std::optional<QJsonObject> sendCommand(const QJsonObject &request, const QString &name, int timeoutMs,
                                                  bool *reached = nullptr);

    // The same for commands that send events first: `onEvent` gets each {"event": ...} line;
    // returns the answer, or nullopt when the connection ended without one (or none listens).
    static std::optional<QJsonObject> streamCommand(const QJsonObject &request, const QString &name,
                                                    const std::function<void(const QJsonObject &event)> &onEvent,
                                                    bool *reached = nullptr);

    // Starts listening; false if another w+ already listens on the name.
    bool listen();
    bool isListening() const;

    // The start of w+: either hands `files` to the w+ that runs or is just starting (HandedOver:
    // quit), or becomes that one (Primary: listening at once, before the window exists). Several
    // starts at the same moment (Explorer starts one process per selected file) agree through a
    // lock file: one becomes the primary, the others wait up to `waitMs` until it listens.
    enum class Role { HandedOver, Primary };
    Role claim(const QStringList &files, const QString &workingDirectory, int waitMs = 10000, bool readOnly = false);
    // While off, files from other starts are kept (the window is not there yet); switching on
    // delivers them in order. On by default; claim() switches it off.
    void setReceiving(bool on);

    // Where the lock of `name` lives (per user).
    static QString lockPath(const QString &name);

    // Answers the command line's commands; without a handler they are refused. Called
    // on the GUI thread; `reply` may be called later (a question to the user first), once.
    // `reply` may also be called several times with {"event": ...} before the answer (watch);
    // `alive` tells whether the command line still waits (false once it went away).
    using Reply = std::function<void(const QJsonObject &answer)>;
    using Alive = std::function<bool()>;
    using CommandHandler = std::function<void(const QJsonObject &request, Reply reply, Alive alive)>;
    void setCommandHandler(CommandHandler handler) { m_commands = std::move(handler); }

signals:
    // A second start: its files (may be empty: just come to the front); "path:line:column" allowed.
    void filesReceived(const QStringList &files, bool readOnly);

private:
    void deliver(std::function<void()> action);

    QString m_name;
    QLocalServer *m_server = nullptr;
    std::unique_ptr<QLockFile> m_lock;
    bool m_receiving = true;
    std::vector<std::function<void()>> m_pending;
    CommandHandler m_commands;
};

} // namespace wplus
