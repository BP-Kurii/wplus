#include "app/RemoteFiles.h"

#include "app/ProgressCenter.h"
#include "core/FtpReply.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMessageBox>
#include <QProcess>
#include <QProgressDialog>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QWidget>

#include <atomic>
#include <cstdio>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace wplus {

namespace {

QString s_copiesFolder;
RemoteFiles::Asker s_asker;

constexpr int kTimeoutMs = 20000;
constexpr int kMaxLoginAttempts = 3;

bool isFtp(const QUrl &url)
{
    return url.scheme() == QLatin1String("ftp") || url.scheme() == QLatin1String("ftps");
}

// Host and user name go to the sftp program's command line: nothing that could be read as an
// option or split into several arguments.
bool safeForCommandLine(const QString &text)
{
    if (text.startsWith(QLatin1Char('-')))
        return false;
    for (const QChar c : text) {
        if (c.isSpace() || c.unicode() < 0x20 || c == QLatin1Char('\'') || c == QLatin1Char('"') || c == QLatin1Char('\\'))
            return false;
    }
    return true;
}

// The file name for the copy: the last part of the address without characters that file
// systems or sftp's globbing treat specially.
QString copyName(const QUrl &url)
{
    QString name = QFileInfo(url.path(QUrl::FullyDecoded)).fileName();
    static const QRegularExpression unsafe(QStringLiteral("[\\\\/:*?\"<>|\\[\\]\\x00-\\x1f]"));
    name.replace(unsafe, QStringLiteral("_"));
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String(".."))
        name = QStringLiteral("file");
    return name;
}

// A path in sftp's batch language: quoted, with its globbing characters escaped.
QString sftpQuoted(const QString &path)
{
    QString out = QStringLiteral("\"");
    for (const QChar c : path) {
        if (c == QLatin1Char('"') || c == QLatin1Char('\\') || c == QLatin1Char('*') || c == QLatin1Char('?')
            || c == QLatin1Char('[') || c == QLatin1Char(']'))
            out += QLatin1Char('\\');
        out += c;
    }
    return out + QLatin1Char('"');
}

// The path on the server. FTP: relative to the login folder like curl ("ftp://h/a/b" is "a/b";
// "ftp://h/%2Fetc/x" is "/etc/x"). SFTP: absolute, "/~/" for the home folder.
QString serverPath(const QUrl &url)
{
    QString path = url.path(QUrl::FullyDecoded);
    if (isFtp(url))
        return path.startsWith(QLatin1Char('/')) ? path.mid(1) : path;
    if (path.startsWith(QLatin1String("/~/")))
        return path.mid(3);
    return path;
}

QString sftpProgram()
{
    const QString chosen = qEnvironmentVariable("WPLUS_SFTP_PROGRAM");
    if (!chosen.isEmpty())
        return chosen;
    QString found = QStandardPaths::findExecutable(QStringLiteral("sftp"));
#ifdef Q_OS_WIN
    if (found.isEmpty()) {
        const QString system = qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows")) + QStringLiteral("/System32/OpenSSH/sftp.exe");
        if (QFileInfo::exists(system))
            found = system;
    }
#endif
    return found;
}

QByteArray randomHex(int bytes)
{
    QByteArray raw(bytes, Qt::Uninitialized);
    for (char &c : raw)
        c = char(QRandomGenerator::system()->bounded(256));
    return raw.toHex();
}

// ---------------------------------------------------------------- FTP (blocking, on a worker)

class FtpSession
{
public:
    FtpSession(const QUrl &url, const std::atomic_bool &cancel, std::function<bool(const QString &)> confirm)
        : m_url(url)
        , m_cancel(cancel)
        , m_confirm(std::move(confirm))
    {
    }

    struct Outcome
    {
        bool ok = false;
        bool loginFailed = false;
        bool writable = true;
        QString error;
    };

    Outcome run(const QString &user, const QString &password, bool upload, const QString &localPath,
                const std::function<void(qint64, qint64)> &progress)
    {
        Outcome out;
        const bool tls = m_url.scheme() == QLatin1String("ftps");
        auto *control = tls ? new QSslSocket : new QTcpSocket;
        m_control.reset(control);
        control->connectToHost(m_url.host(), quint16(m_url.port(21)));
        if (!waitFor([&] { return control->waitForConnected(200); }, control)) {
            out.error = control->errorString();
            return out;
        }
        QString text;
        if (reply(&text) != 220)
            return failed(out, text);
        if (tls) {
            if (command("AUTH TLS", &text) != 234)
                return failed(out, QCoreApplication::translate("wplus::RemoteFiles", "The server does not offer TLS: %1").arg(text));
            if (!encrypt(static_cast<QSslSocket *>(control), &out.error))
                return out;
        }
        int code = command("USER " + (user.isEmpty() ? QByteArray("anonymous") : user.toUtf8()), &text);
        if (code == 331)
            code = command("PASS " + (user.isEmpty() ? QByteArray("anonymous@") : password.toUtf8()), &text);
        if (code != 230 && code != 202) {
            out.loginFailed = code == 530;
            return failed(out, text);
        }
        if (tls) {
            command("PBSZ 0", &text);
            if (command("PROT P", &text) != 200)
                return failed(out, text);
        }
        command("OPTS UTF8 ON", &text);
        if (command("TYPE I", &text) != 200)
            return failed(out, text);
        const QByteArray path = serverPath(m_url).toUtf8();
        qint64 size = -1;
        if (!upload) {
            if (command("SIZE " + path, &text) == 213)
                size = Ftp::replySize(text).value_or(-1);
            // The file's permissions where the server tells them (RFC 3659): "perm=...w...".
            if (command("MLST " + path, &text) == 250)
                out.writable = Ftp::mayWrite(text).value_or(true);
        }
        std::unique_ptr<QTcpSocket> data = openData(tls, &out.error);
        if (!data)
            return out;
        QFile file(localPath);
        if (!file.open(upload ? QIODevice::ReadOnly : QIODevice::WriteOnly)) {
            out.error = file.errorString();
            return out;
        }
        code = command((upload ? "STOR " : "RETR ") + path, &text);
        if (code != 150 && code != 125)
            return failed(out, text);
        if (tls && !encrypt(static_cast<QSslSocket *>(data.get()), &out.error))
            return out;
        qint64 done = 0;
        if (upload) {
            const qint64 total = file.size();
            while (!file.atEnd()) {
                if (m_cancel)
                    return out;
                const QByteArray chunk = file.read(256 * 1024);
                data->write(chunk);
                while (data->bytesToWrite() > 0) {
                    if (!waitFor([&] { return data->waitForBytesWritten(200); }, data.get())) {
                        out.error = data->errorString();
                        return out;
                    }
                }
                done += chunk.size();
                progress(done, total);
            }
            if (auto *ssl = qobject_cast<QSslSocket *>(data.get()))
                ssl->flush();
            data->disconnectFromHost();
            if (data->state() != QAbstractSocket::UnconnectedState)
                data->waitForDisconnected(kTimeoutMs);
        } else {
            for (;;) {
                if (m_cancel)
                    return out;
                if (data->bytesAvailable() == 0 && !data->waitForReadyRead(200)) {
                    if (data->state() == QAbstractSocket::UnconnectedState)
                        break;
                    if (++m_idle > kTimeoutMs / 200) {
                        out.error = QCoreApplication::translate("wplus::RemoteFiles", "The server stopped sending.");
                        return out;
                    }
                    continue;
                }
                m_idle = 0;
                const QByteArray chunk = data->readAll();
                if (file.write(chunk) != chunk.size()) {
                    out.error = file.errorString();
                    return out;
                }
                done += chunk.size();
                progress(done, size);
            }
        }
        file.close();
        code = reply(&text);
        if (code != 226 && code != 250)
            return failed(out, text);
        command("QUIT", &text);
        out.ok = true;
        return out;
    }

private:
    Outcome &failed(Outcome &out, const QString &text)
    {
        if (out.error.isEmpty())
            out.error = text.isEmpty() ? m_control->errorString() : text.trimmed();
        return out;
    }

    // Waits in steps, so cancelling and the overall timeout both work.
    bool waitFor(const std::function<bool()> &step, QAbstractSocket *socket)
    {
        for (int waited = 0; waited < kTimeoutMs && !m_cancel; waited += 200) {
            if (step())
                return true;
            if (socket->error() != QAbstractSocket::SocketTimeoutError && socket->error() != QAbstractSocket::UnknownSocketError)
                return false;
        }
        return false;
    }

    // A reply: its code (-1 when none came or the server broke the protocol) and its text;
    // multi-line replies are joined. Ftp::ReplyReader keeps lines and replies within limits.
    int reply(QString *text)
    {
        text->clear();
        for (;;) {
            if (const auto r = m_reader.next()) {
                *text = r->text;
                return r->code;
            }
            if (m_reader.failed()) {
                *text = QCoreApplication::translate("wplus::RemoteFiles", "The server does not answer as an FTP server.");
                return -1;
            }
            if (m_control->bytesAvailable() == 0 && !waitFor([&] { return m_control->waitForReadyRead(200); }, m_control.get()))
                return -1;
            m_reader.feed(m_control->read(64 * 1024));
        }
    }

    int command(const QByteArray &text, QString *answer)
    {
        if (m_cancel)
            return -1;
        m_control->write(text + "\r\n");
        m_control->flush();
        return reply(answer);
    }

    bool encrypt(QSslSocket *socket, QString *error)
    {
        socket->setPeerVerifyName(m_url.host());
        if (socket != m_control.get()) {
            // Many servers want the data connection to resume the control connection's session.
            QSslConfiguration config = socket->sslConfiguration();
            config.setSessionTicket(static_cast<QSslSocket *>(m_control.get())->sslConfiguration().sessionTicket());
            socket->setSslConfiguration(config);
        }
        if (!m_acceptedErrors.isEmpty())
            socket->ignoreSslErrors(m_acceptedErrors);
        socket->startClientEncryption();
        if (waitFor([&] { return socket->waitForEncrypted(200); }, socket))
            return true;
        const QList<QSslError> errors = socket->sslHandshakeErrors();
        if (!errors.isEmpty() && m_acceptedErrors.isEmpty()) {
            QStringList lines;
            for (const QSslError &e : errors)
                lines << e.errorString();
            const QSslCertificate certificate = errors.front().certificate();
            const QString question = QCoreApplication::translate("wplus::RemoteFiles",
                                                                 "The certificate of %1 is not trusted:\n%2\n\nSHA-256 fingerprint:\n%3\n\nConnect anyway?")
                                         .arg(m_url.host(), lines.join(QLatin1Char('\n')),
                                              QString::fromLatin1(certificate.digest(QCryptographicHash::Sha256).toHex(':')));
            if (m_confirm && m_confirm(question)) {
                m_acceptedErrors = errors;
                *error = QStringLiteral("retry-tls");
                return false;
            }
        }
        *error = socket->errorString();
        return false;
    }

    std::unique_ptr<QTcpSocket> openData(bool tls, QString *error)
    {
        QString text;
        quint16 port = 0;
        if (const int code = command("EPSV", &text); code == 229)
            port = Ftp::passivePort(code, text).value_or(0);
        if (port == 0) {
            const int code = command("PASV", &text);
            port = Ftp::passivePort(code, text).value_or(0);
        }
        if (port == 0) {
            *error = text.isEmpty() ? QCoreApplication::translate("wplus::RemoteFiles", "The server offers no passive data connection.") : text;
            return nullptr;
        }
        // Always the host of the control connection, never an address the server names.
        std::unique_ptr<QTcpSocket> data(tls ? new QSslSocket : new QTcpSocket);
        data->connectToHost(m_control->peerAddress(), port);
        if (!waitFor([&] { return data->waitForConnected(200); }, data.get())) {
            *error = data->errorString();
            return nullptr;
        }
        return data;
    }

    QUrl m_url;
    const std::atomic_bool &m_cancel;
    std::function<bool(const QString &)> m_confirm;
    std::unique_ptr<QTcpSocket> m_control;
    Ftp::ReplyReader m_reader;
    QList<QSslError> m_acceptedErrors;
    int m_idle = 0;

public:
    QList<QSslError> acceptedErrors() const { return m_acceptedErrors; }
    void setAcceptedErrors(const QList<QSslError> &errors) { m_acceptedErrors = errors; }
};

} // namespace

struct RemoteFiles::Job
{
    QUrl url;
    bool upload = false;
    QString localPath;
    std::function<void(bool ok, const QString &error, bool writable)> done;
    QPointer<ProgressTask> task;
    std::atomic_bool cancel{false};
    bool cancelled = false; // by the user in a question
    QString password;       // entered in this job, kept for the session when it worked
    bool usedCache = false;
    int attempts = 0;
    QList<QSslError> acceptedErrors;
    QThread *thread = nullptr;
    QProcess *process = nullptr;
    QLocalServer *askpass = nullptr;
    QByteArray token;
};

RemoteFiles::RemoteFiles(QWidget *window, ProgressCenter *progress)
    : QObject(window)
    , m_window(window)
    , m_progress(progress)
{
}

RemoteFiles::~RemoteFiles() = default;

bool RemoteFiles::isRemote(const QUrl &url)
{
    const QString scheme = url.scheme().toLower();
    // No line breaks or other control characters anywhere: they would start a second FTP command
    // or sftp batch line (a link in a document can be made by anyone).
    return (scheme == QLatin1String("ftp") || scheme == QLatin1String("ftps") || scheme == QLatin1String("sftp"))
           && !url.host().isEmpty() && url.path().size() > 1 && !url.path().endsWith(QLatin1Char('/'))
           && Ftp::safeArgument(url.path(QUrl::FullyDecoded)) && Ftp::safeArgument(url.userName(QUrl::FullyDecoded))
           && Ftp::safeArgument(url.password(QUrl::FullyDecoded)) && Ftp::safeArgument(url.host());
}

QString RemoteFiles::displayAddress(const QUrl &url)
{
    return url.toString(QUrl::RemovePassword);
}

QString RemoteFiles::copiesFolder()
{
    if (!s_copiesFolder.isEmpty())
        return s_copiesFolder;
    return QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath(QStringLiteral("wplus-remote"));
}

void RemoteFiles::setCopiesFolder(const QString &folder)
{
    s_copiesFolder = folder;
}

void RemoteFiles::setAsker(Asker asker)
{
    s_asker = std::move(asker);
}

void RemoteFiles::track(const QString &localPath, const QUrl &url)
{
    m_tracked.insert(QFileInfo(localPath).absoluteFilePath(), url.adjusted(QUrl::RemovePassword));
}

QUrl RemoteFiles::addressOf(const QString &localPath) const
{
    if (localPath.isEmpty())
        return {};
    return m_tracked.value(QFileInfo(localPath).absoluteFilePath());
}

QString RemoteFiles::key(const QUrl &url) const
{
    return url.scheme() + QStringLiteral("://") + url.userName() + QLatin1Char('@') + url.host() + QLatin1Char(':')
           + QString::number(url.port(-1));
}

std::optional<QString> RemoteFiles::ask(const QUrl &url, const QString &prompt, bool secret, bool *fromCache)
{
    if (fromCache)
        *fromCache = false;
    if (s_asker)
        return s_asker(prompt, secret);
    if (!secret) {
        QMessageBox box(QMessageBox::Question, tr("Connect to %1").arg(url.host()), prompt.trimmed(), QMessageBox::Yes | QMessageBox::No,
                        m_window);
        box.setObjectName(QStringLiteral("remoteHostQuestion"));
        box.setTextFormat(Qt::PlainText);
        return box.exec() == QMessageBox::Yes ? QStringLiteral("yes") : QStringLiteral("no");
    }
    QInputDialog dialog(m_window);
    dialog.setObjectName(QStringLiteral("remotePasswordDialog"));
    dialog.setWindowTitle(tr("Connect to %1").arg(url.host()));
    dialog.setLabelText(prompt.trimmed());
    dialog.setTextEchoMode(QLineEdit::Password);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return dialog.textValue();
}

void RemoteFiles::download(const QUrl &url, std::function<void(const Download &)> done)
{
    // Old copies (a week) go, unless a tab still uses them.
    const QString base = copiesFolder();
    QDir(base).mkpath(QStringLiteral("."));
    for (const QFileInfo &old : QDir(base).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (old.isSymLink() || old.lastModified().secsTo(QDateTime::currentDateTime()) < 7 * 24 * 3600)
            continue;
        const QString prefix = old.absoluteFilePath() + QLatin1Char('/');
        const bool used = std::any_of(m_tracked.keyBegin(), m_tracked.keyEnd(), [&](const QString &p) { return p.startsWith(prefix); });
        if (!used)
            QDir(old.absoluteFilePath()).removeRecursively();
    }
    QTemporaryDir folder(QDir(base).filePath(QStringLiteral("XXXXXX")));
    folder.setAutoRemove(false);
    auto job = std::make_shared<Job>();
    job->url = url;
    job->localPath = QDir(folder.path()).filePath(copyName(url));
    if (!folder.isValid()) {
        done({{}, true, tr("The file could not be saved in the temporary folder.")});
        return;
    }
    if (m_progress)
        job->task = m_progress->begin(tr("Downloading %1").arg(url.fileName()));
    job->done = [job, done = std::move(done)](bool ok, const QString &error, bool writable) {
        if (!ok)
            QDir(QFileInfo(job->localPath).absolutePath()).removeRecursively();
        done({ok ? job->localPath : QString(), writable, error});
    };
    isFtp(url) ? runFtp(job) : runSftp(job);
}

bool RemoteFiles::upload(const QString &localPath, const QUrl &url, QString *error)
{
    auto job = std::make_shared<Job>();
    job->url = url;
    job->upload = true;
    job->localPath = localPath;
    bool finished = false;
    bool ok = false;
    QEventLoop loop;
    job->done = [&](bool success, const QString &problem, bool) {
        finished = true;
        ok = success;
        if (error)
            *error = problem;
        loop.quit();
    };
    QProgressDialog dialog(tr("Uploading to %1...").arg(url.host()), tr("Cancel"), 0, 0, m_window);
    dialog.setObjectName(QStringLiteral("remoteUploadDialog"));
    dialog.setWindowTitle(tr("Save"));
    dialog.setMinimumDuration(500);
    dialog.setValue(0); // starts the timer: the dialog shows after half a second
    connect(&dialog, &QProgressDialog::canceled, &loop, [job] {
        job->cancel = true;
        job->cancelled = true;
        if (job->process)
            job->process->kill();
    });
    isFtp(url) ? runFtp(job) : runSftp(job);
    if (!finished)
        loop.exec();
    return ok;
}

// ---------------------------------------------------------------- FTP

void RemoteFiles::runFtp(std::shared_ptr<Job> job)
{
    const QUrl url = job->url;
    // The password: from the address, the session, or asked.
    QString password = url.password();
    if (!url.userName().isEmpty() && password.isEmpty()) {
        if (job->attempts == 0 && m_passwords.contains(key(url))) {
            password = m_passwords.value(key(url));
            job->usedCache = true;
        } else {
            const auto entered = ask(url, tr("Password for %1 on %2:").arg(url.userName(), url.host()), true, nullptr);
            if (!entered) {
                if (job->task)
                    job->task->finish();
                job->done(false, QString(), true);
                return;
            }
            password = *entered;
            job->password = password;
            job->usedCache = false;
        }
    }
    ++job->attempts;
    QPointer<RemoteFiles> self(this);
    QPointer<ProgressTask> task = job->task;
    job->thread = QThread::create([self, job, url, password, task] {
        FtpSession session(url, job->cancel, [self, url](const QString &question) {
            bool yes = false;
            if (self)
                QMetaObject::invokeMethod(
                    self,
                    [&] {
                        const auto answer = self->ask(url, question, false, nullptr);
                        yes = answer && *answer == QLatin1String("yes");
                    },
                    Qt::BlockingQueuedConnection);
            return yes;
        });
        session.setAcceptedErrors(job->acceptedErrors);
        FtpSession::Outcome out = session.run(url.userName(), password, job->upload, job->localPath, [task](qint64 done, qint64 total) {
            QMetaObject::invokeMethod(QCoreApplication::instance(), [task, done, total] {
                if (task && total > 0) {
                    task->setRange(total);
                    task->setValue(done);
                }
            });
        });
        job->acceptedErrors = session.acceptedErrors();
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, job, out] {
            job->thread = nullptr; // deleted when it has finished
            if (!self)
                return;
            if (!out.ok && out.error == QLatin1String("retry-tls")) { // the user accepted the certificate
                self->runFtp(job);
                return;
            }
            if (!out.ok && out.loginFailed && !job->cancel && job->attempts < kMaxLoginAttempts && !job->url.userName().isEmpty()) {
                self->m_passwords.remove(self->key(job->url));
                self->runFtp(job);
                return;
            }
            if (out.ok && !job->password.isEmpty())
                self->m_passwords.insert(self->key(job->url), job->password);
            const QString error = job->cancel ? QString() : out.ok ? QString() : out.error.isEmpty() ? tr("The connection failed.") : out.error;
            if (job->task)
                out.ok || error.isEmpty() ? job->task->finish() : job->task->fail(error);
            job->done(out.ok, error, out.writable);
        });
    });
    connect(job->thread, &QThread::finished, job->thread, &QObject::deleteLater);
    job->thread->start();
}

// ---------------------------------------------------------------- SFTP

void RemoteFiles::runSftp(std::shared_ptr<Job> job)
{
    const QUrl url = job->url;
    const auto fail = [job](const QString &error) {
        if (job->task)
            job->task->fail(error);
        job->done(false, error, true);
    };
    const QString program = sftpProgram();
    if (program.isEmpty()) {
        fail(tr("The sftp program of OpenSSH is not installed (on Windows: Settings > Optional features > OpenSSH Client)."));
        return;
    }
    if (!safeForCommandLine(url.host()) || !safeForCommandLine(url.userName())) {
        fail(tr("The address is not valid."));
        return;
    }
    // ssh asks for passwords and host keys through SSH_ASKPASS: w+ itself, which forwards the
    // question to this server (only this user's programs can connect, and only with the token).
    job->token = randomHex(16);
    job->askpass = new QLocalServer(this);
    job->askpass->setSocketOptions(QLocalServer::UserAccessOption);
    const QString name = QStringLiteral("wplus-askpass-") + QString::fromLatin1(randomHex(8));
    if (!job->askpass->listen(name)) {
        fail(job->askpass->errorString());
        return;
    }
    QLocalServer *server = job->askpass;
    connect(server, &QLocalServer::newConnection, this, [this, job, server] {
        while (QLocalSocket *socket = server->nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QLocalSocket::readyRead, this, [this, job, socket] {
                if (socket->property("answered").toBool())
                    return;
                const QList<QByteArray> lines = socket->peek(64 * 1024).split('\n');
                if (lines.size() < 3)
                    return; // not all there yet
                socket->setProperty("answered", true);
                socket->readAll();
                if (lines[0] != job->token) {
                    socket->write("0\n");
                    socket->disconnectFromServer();
                    return;
                }
                const QString prompt = QString::fromUtf8(QByteArray::fromBase64(lines[1]));
                const bool question = prompt.contains(QLatin1String("(yes/no"), Qt::CaseInsensitive);
                std::optional<QString> answer;
                if (!question && !job->usedCache && m_passwords.contains(key(job->url))) {
                    answer = m_passwords.value(key(job->url));
                    job->usedCache = true;
                } else {
                    if (!question)
                        m_passwords.remove(key(job->url)); // the kept one was wrong
                    answer = ask(job->url, prompt, !question, nullptr);
                    if (!question && answer)
                        job->password = *answer;
                }
                if (!answer)
                    job->cancelled = true;
                socket->write(answer ? "1 " + answer->toUtf8().toBase64() + "\n" : QByteArray("0\n"));
                socket->flush();
                socket->disconnectFromServer();
            });
        }
    });

    auto *process = new QProcess(this);
    job->process = process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("SSH_ASKPASS"), QCoreApplication::applicationFilePath());
    environment.insert(QStringLiteral("SSH_ASKPASS_REQUIRE"), QStringLiteral("force"));
    if (environment.value(QStringLiteral("DISPLAY")).isEmpty())
        environment.insert(QStringLiteral("DISPLAY"), QStringLiteral(":0")); // older ssh: askpass only with a display
    environment.insert(QStringLiteral("WPLUS_ASKPASS_SOCKET"), job->askpass->fullServerName());
    environment.insert(QStringLiteral("WPLUS_ASKPASS_TOKEN"), QString::fromLatin1(job->token));
    process->setProcessEnvironment(environment);
#ifdef Q_OS_UNIX
    // No terminal: ssh would ask there (in the terminal w+ was started from), not through w+.
    process->setChildProcessModifier([] { ::setsid(); });
#endif
    QStringList arguments{QStringLiteral("-o"), QStringLiteral("BatchMode=no"), QStringLiteral("-o"), QStringLiteral("ConnectTimeout=20")};
    if (url.port() > 0)
        arguments << QStringLiteral("-P") << QString::number(url.port());
    const QString host = url.host().contains(QLatin1Char(':')) ? QLatin1Char('[') + url.host() + QLatin1Char(']') : url.host();
    arguments << QStringLiteral("-b") << QStringLiteral("-") << QStringLiteral("--")
              << (url.userName().isEmpty() ? host : url.userName() + QLatin1Char('@') + host);
    const QString remote = sftpQuoted(serverPath(url));
    const QString local = sftpQuoted(QDir::fromNativeSeparators(job->localPath));
    const QByteArray batch = ((job->upload ? QStringLiteral("put %1 %2") : QStringLiteral("get %2 %1")).arg(local, remote) + QLatin1Char('\n')).toUtf8();
    const auto complete = [this, job, process](int exitCode, bool normal, const QString &startError) {
        if (!job->process)
            return; // already reported
        process->deleteLater();
        job->process = nullptr;
        job->askpass->deleteLater();
        job->askpass = nullptr;
        const bool ok = normal && exitCode == 0 && !job->cancel && (job->upload || QFileInfo::exists(job->localPath));
        QString error = startError;
        if (!ok && error.isEmpty() && !job->cancelled && !job->cancel) {
            // sftp's own messages, without the echo of the batch commands.
            QStringList lines;
            for (const QString &line : QString::fromLocal8Bit(process->readAllStandardError()).split(QLatin1Char('\n'))) {
                const QString clean = line.trimmed();
                if (!clean.isEmpty() && !clean.startsWith(QLatin1String("sftp>")))
                    lines << clean;
            }
            error = lines.isEmpty() ? tr("sftp ended with code %1.").arg(exitCode) : lines.mid(std::max<qsizetype>(0, lines.size() - 4)).join(QLatin1Char('\n'));
        }
        if (ok && !job->password.isEmpty())
            m_passwords.insert(key(job->url), job->password);
        if (job->task)
            ok || error.isEmpty() ? job->task->finish() : job->task->fail(error);
        job->done(ok, error, true);
    };
    connect(process, &QProcess::finished, this, [complete](int exitCode, QProcess::ExitStatus status) {
        complete(exitCode, status == QProcess::NormalExit, QString());
    });
    connect(process, &QProcess::errorOccurred, this, [complete, process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            complete(-1, false, tr("sftp could not be started: %1").arg(process->errorString()));
    });
    process->start(program, arguments);
    process->write(batch);
    process->closeWriteChannel();
}

// ---------------------------------------------------------------- SSH_ASKPASS

bool RemoteFiles::runAskpass(int argc, char *argv[], int *exitCode)
{
    const QByteArray socketName = qgetenv("WPLUS_ASKPASS_SOCKET");
    if (socketName.isEmpty() || argc < 2)
        return false;
    *exitCode = 1;
    QCoreApplication app(argc, argv);
    QLocalSocket socket;
    socket.connectToServer(QString::fromLocal8Bit(socketName));
    if (!socket.waitForConnected(5000))
        return true;
    socket.write(qgetenv("WPLUS_ASKPASS_TOKEN") + '\n' + QByteArray(argv[1]).toBase64() + "\n\n");
    socket.flush();
    QByteArray answer;
    // The user may take a while to type the password.
    while (!answer.contains('\n') && socket.state() == QLocalSocket::ConnectedState) {
        socket.waitForReadyRead(1000);
        answer += socket.readAll();
    }
    answer += socket.readAll();
    if (!answer.startsWith("1 "))
        return true;
    const QByteArray text = QByteArray::fromBase64(answer.mid(2).trimmed()) + '\n';
#ifdef Q_OS_WIN
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text.constData(), DWORD(text.size()), &written, nullptr);
#else
    std::fwrite(text.constData(), 1, size_t(text.size()), stdout);
    std::fflush(stdout);
#endif
    *exitCode = 0;
    return true;
}

} // namespace wplus
