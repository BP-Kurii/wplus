#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

#include <functional>
#include <memory>
#include <optional>

class QLocalServer;
class QWidget;

namespace wplus {

class ProgressCenter;

// Files on FTP, FTPS (explicit TLS) and SFTP servers (File > Open Address, Ctrl+Shift+Click):
// downloaded into a copy below <temp>/wplus-remote, opened from there, and uploaded again when
// the copy is saved. FTP is w+'s own small client (Qt Network); SFTP runs the installed OpenSSH
// `sftp` program, so the user's keys, agent, known_hosts and ~/.ssh/config apply. Passwords and
// host keys are asked in the window: ssh calls w+ itself as SSH_ASKPASS, which asks this object
// through a local socket. Passwords are kept for the session only, never written.
class RemoteFiles : public QObject
{
    Q_OBJECT

public:
    explicit RemoteFiles(QWidget *window, ProgressCenter *progress = nullptr);
    ~RemoteFiles() override;

    static bool isRemote(const QUrl &url); // ftp, ftps or sftp with a host and a file path
    // The address as shown (no password).
    static QString displayAddress(const QUrl &url);

    struct Download
    {
        QString localPath; // empty: failed or cancelled
        bool writable = true; // false when the server says the file cannot be written
        QString error;     // empty with an empty path: cancelled
    };
    // Downloads `url` into a folder of its own; `done` runs on this thread.
    void download(const QUrl &url, std::function<void(const Download &)> done);
    // Uploads `localPath` to `url`; waits (the window stays responsive, a progress bar shows)
    // and returns false with `error` (empty: cancelled).
    bool upload(const QString &localPath, const QUrl &url, QString *error);

    // The copies and their addresses.
    void track(const QString &localPath, const QUrl &url);
    QUrl addressOf(const QString &localPath) const;
    QHash<QString, QUrl> tracked() const { return m_tracked; }

    // The folder for the copies; tests set their own.
    static QString copiesFolder();
    static void setCopiesFolder(const QString &folder);

    // For tests: answers the questions instead of dialogs. `secret`: a password or passphrase
    // (an empty optional cancels), otherwise a yes/no question about a host key ("yes"/"no").
    using Asker = std::function<std::optional<QString>(const QString &prompt, bool secret)>;
    static void setAsker(Asker asker);

    // main(): w+ started by ssh as SSH_ASKPASS. Returns true (and the exit code) when it was.
    static bool runAskpass(int argc, char *argv[], int *exitCode);

private:
    struct Job;
    void runFtp(std::shared_ptr<Job> job);
    void runSftp(std::shared_ptr<Job> job);
    std::optional<QString> ask(const QUrl &url, const QString &prompt, bool secret, bool *fromCache);
    QString key(const QUrl &url) const;

    QPointer<QWidget> m_window;
    QPointer<ProgressCenter> m_progress;
    QHash<QString, QUrl> m_tracked;           // copy (absolute path): its address
    QHash<QString, QString> m_passwords;      // "scheme://user@host:port": the session's password
};

} // namespace wplus
