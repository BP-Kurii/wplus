// Files on FTP and SFTP servers: File > Open Address downloads a copy, saving it uploads it
// again; passwords are asked once per session; a server that refuses writing opens read-only.
// FTP runs against a small server in this test, SFTP against fake_sftp (which asks for the
// password through SSH_ASKPASS, that is this program started again).

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "app/RemoteFiles.h"
#include "core/Document.h"
#include "core/FtpReply.h"
#include "editor/EditorView.h"

#include <QApplication>
#include <QMessageBox>
#include <QTimer>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

using namespace wplus;

namespace {

// Just enough FTP: login, TYPE, SIZE, MLST, EPSV, RETR, STOR, QUIT.
class FakeFtpServer : public QObject
{
public:
    QHash<QString, QByteArray> files; // path as the client names it: contents
    QString password = QStringLiteral("secret");
    bool writable = true;
    int logins = 0;
    QStringList commands;

    FakeFtpServer() { m_server.listen(QHostAddress::LocalHost); connect(&m_server, &QTcpServer::newConnection, this, &FakeFtpServer::accept); }
    quint16 port() const { return m_server.serverPort(); }

private:
    void accept()
    {
        while (QTcpSocket *control = m_server.nextPendingConnection()) {
            control->write("220 fake ready\r\n");
            connect(control, &QTcpSocket::readyRead, this, [this, control] {
                while (control->canReadLine())
                    handle(control, QString::fromUtf8(control->readLine()).trimmed());
            });
        }
    }

    void handle(QTcpSocket *control, const QString &line)
    {
        commands << line;
        const QString verb = line.section(QLatin1Char(' '), 0, 0).toUpper();
        const QString argument = line.section(QLatin1Char(' '), 1);
        const auto say = [control](const QByteArray &text) { control->write(text + "\r\n"); };
        if (verb == QLatin1String("USER")) {
            say("331 password please");
        } else if (verb == QLatin1String("PASS")) {
            ++logins;
            say(argument == password ? "230 in" : "530 wrong");
        } else if (verb == QLatin1String("TYPE") || verb == QLatin1String("OPTS")) {
            say("200 ok");
        } else if (verb == QLatin1String("SIZE")) {
            say(files.contains(argument) ? "213 " + QByteArray::number(files.value(argument).size()) : QByteArray("550 no"));
        } else if (verb == QLatin1String("MLST")) {
            say("250-Listing " + argument.toUtf8());
            say(" type=file;perm=" + QByteArray(writable ? "adfrw" : "r") + "; " + argument.toUtf8());
            say("250 End");
        } else if (verb == QLatin1String("EPSV")) {
            m_data = std::make_unique<QTcpServer>();
            m_data->listen(QHostAddress::LocalHost);
            say("229 Entering Extended Passive Mode (|||" + QByteArray::number(m_data->serverPort()) + "|)");
        } else if (verb == QLatin1String("RETR")) {
            if (!files.contains(argument)) {
                say("550 not found");
                return;
            }
            say("150 sending");
            const QByteArray content = files.value(argument);
            withData([this, control, content](QTcpSocket *data) {
                data->write(content);
                data->disconnectFromHost();
                control->write("226 done\r\n");
            });
        } else if (verb == QLatin1String("STOR")) {
            if (!writable) {
                say("550 permission denied");
                return;
            }
            say("150 receiving");
            withData([this, control, argument](QTcpSocket *data) {
                auto buffer = std::make_shared<QByteArray>();
                connect(data, &QTcpSocket::readyRead, data, [data, buffer] { *buffer += data->readAll(); });
                connect(data, &QTcpSocket::disconnected, this, [this, data, buffer, control, argument] {
                    *buffer += data->readAll();
                    files.insert(argument, *buffer);
                    control->write("226 stored\r\n");
                });
            });
        } else if (verb == QLatin1String("QUIT")) {
            say("221 bye");
            control->disconnectFromHost();
        } else {
            say("502 not implemented");
        }
    }

    void withData(std::function<void(QTcpSocket *)> use)
    {
        QTcpServer *data = m_data.get();
        const auto take = [data, use] {
            if (QTcpSocket *socket = data->nextPendingConnection())
                use(socket);
        };
        if (data->hasPendingConnections())
            take();
        else
            connect(data, &QTcpServer::newConnection, this, take);
    }

    QTcpServer m_server;
    std::unique_ptr<QTcpServer> m_data;
};

} // namespace

class TestRemoteFiles : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;
    QStringList m_prompts;
    QStringList m_answers; // given in turn; empty: cancel

    MainWindow &window()
    {
        if (!m_window) {
            m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
            m_window = std::make_unique<MainWindow>(m_settings.get());
        }
        return *m_window;
    }
    EditorView *openRemote(const QString &address)
    {
        MainWindow &w = window();
        const int before = w.findChildren<EditorView *>().size();
        w.openRemote(QUrl(address));
        if (!QTest::qWaitFor([&] { return w.findChildren<EditorView *>().size() > before; }, 20000))
            return nullptr;
        return w.currentEditor();
    }
    // File > Save on the current tab; true when the text counts as saved afterwards.
    bool save()
    {
        // An error box (a failed upload) is closed, so the test goes on.
        QTimer closer;
        connect(&closer, &QTimer::timeout, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                box->accept();
        });
        closer.start(100);
        window().findChild<QAction *>(QStringLiteral("save"))->trigger();
        return !window().currentEditor()->document()->isModified();
    }
    static QByteArray contents(const EditorView *view) { return view->document()->read(0, view->document()->size()); }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        RemoteFiles::setCopiesFolder(m_dir->filePath("copies"));
        m_prompts.clear();
        m_answers.clear();
        RemoteFiles::setAsker([this](const QString &prompt, bool secret) -> std::optional<QString> {
            m_prompts << (secret ? QStringLiteral("secret: ") : QStringLiteral("question: ")) + prompt;
            if (m_answers.isEmpty())
                return std::nullopt;
            return m_answers.takeFirst();
        });
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        RemoteFiles::setAsker({});
        RemoteFiles::setCopiesFolder({});
        m_dir.reset();
    }

    void addresses()
    {
        QVERIFY(RemoteFiles::isRemote(QUrl("ftp://host/dir/file.txt")));
        QVERIFY(RemoteFiles::isRemote(QUrl("sftp://anna@host:2222/~/notes.md")));
        QVERIFY(!RemoteFiles::isRemote(QUrl("sftp://host/dir/"))); // a folder
        QVERIFY(!RemoteFiles::isRemote(QUrl("https://host/file")));
        QCOMPARE(RemoteFiles::displayAddress(QUrl("ftp://anna:pw@host/a")), QStringLiteral("ftp://anna@host/a"));
        QVERIFY(EditorView::isWebLink(QUrl("sftp://host/a"))); // Ctrl+Shift+Click
    }

    // A server is a stranger: replies have limits, odd numbers are refused.
    void hostileServerReplies()
    {
        Ftp::ReplyReader reader;
        reader.feed("220-Welcome\r\n second line\r\n220 ready\r\n2");
        auto reply = reader.next();
        QVERIFY(reply);
        QCOMPARE(reply->code, 220);
        QCOMPARE(reply->text, QStringLiteral("220-Welcome\n second line\n220 ready"));
        QVERIFY(!reader.next()); // "2" is not a whole line yet
        reader.feed("30 in\r\n");
        QCOMPARE(reader.next()->code, 230);

        Ftp::ReplyReader endless;
        endless.feed(QByteArray(Ftp::ReplyReader::kMaxLine + 10, 'x'));
        QVERIFY(endless.failed());
        Ftp::ReplyReader noFtp;
        noFtp.feed("HTTP/1.1 200 OK\r\n");
        QVERIFY(!noFtp.next());
        QVERIFY(noFtp.failed());
        Ftp::ReplyReader tooMany;
        tooMany.feed("250-start\r\n");
        for (int i = 0; i <= Ftp::ReplyReader::kMaxLines; ++i)
            tooMany.feed(" more\r\n");
        QVERIFY(!tooMany.next());
        QVERIFY(tooMany.failed());

        QCOMPARE(Ftp::passivePort(229, QStringLiteral("229 ok (|||50123|)")), std::optional<quint16>(50123));
        QVERIFY(!Ftp::passivePort(229, QStringLiteral("229 ok (|||99999|)")));
        QCOMPARE(Ftp::passivePort(227, QStringLiteral("227 (10,0,0,1,195,80)")), std::optional<quint16>(195 * 256 + 80));
        QVERIFY(!Ftp::passivePort(227, QStringLiteral("227 (10,0,0,1,999,80)")));
        QCOMPARE(Ftp::replySize(QStringLiteral("213 1234")), std::optional<qint64>(1234));
        QVERIFY(!Ftp::replySize(QStringLiteral("213 -5")));
        QCOMPARE(Ftp::mayWrite(QStringLiteral("250-x\n type=file;perm=r; a.txt\n250 End")), std::optional<bool>(false));
        QVERIFY(!Ftp::mayWrite(QStringLiteral("250 no facts")));
        // Line breaks in an address would start a second command (DELE ...).
        QVERIFY(!RemoteFiles::isRemote(QUrl(QStringLiteral("ftp://host/a.txt%0D%0ADELE%20b.txt"))));
        QVERIFY(!RemoteFiles::isRemote(QUrl(QStringLiteral("sftp://host/a%0Arm%20b"))));
    }

    void ftpOpensEditsAndUploads()
    {
        FakeFtpServer server;
        server.files.insert(QStringLiteral("docs/notes.txt"), "first line\n");
        m_answers = {QStringLiteral("wrong"), QStringLiteral("secret")};
        const QString address = QStringLiteral("ftp://anna@127.0.0.1:%1/docs/notes.txt").arg(server.port());
        EditorView *view = openRemote(address);
        QVERIFY(view);
        QCOMPARE(contents(view), QByteArray("first line\n"));
        QCOMPARE(m_prompts.size(), 2); // the wrong password was asked again
        QVERIFY(!view->document()->isReadOnly());
        MainWindow &w = window();
        QVERIFY(w.windowTitle().startsWith(QStringLiteral("ftp://anna@127.0.0.1"))); // the address, not the copy
        view->document()->insert(0, "new ");
        QVERIFY(save());
        QCOMPARE(server.files.value(QStringLiteral("docs/notes.txt")), QByteArray("new first line\n"));
        QVERIFY(!view->document()->isModified());
        QCOMPARE(m_prompts.size(), 2); // the session kept the password
        // Opening it again shows the tab.
        const int tabs = w.findChildren<EditorView *>().size();
        w.openRemote(QUrl(address));
        QCOMPARE(w.findChildren<EditorView *>().size(), tabs);
    }

    void ftpWithoutWriteRightsOpensReadOnly()
    {
        FakeFtpServer server;
        server.writable = false;
        server.password = QStringLiteral("anonymous@"); // what w+ sends without a user name
        server.files.insert(QStringLiteral("readme.txt"), "look only\n");
        EditorView *view = openRemote(QStringLiteral("ftp://127.0.0.1:%1/readme.txt").arg(server.port())); // anonymous
        QVERIFY(view);
        QCOMPARE(contents(view), QByteArray("look only\n"));
        QVERIFY(view->document()->isReadOnly());
        QVERIFY(m_prompts.isEmpty());
    }

    void failedUploadKeepsTheTextUnsaved()
    {
        FakeFtpServer server;
        server.password = QString();
        server.files.insert(QStringLiteral("a.txt"), "a\n");
        m_answers = {QString()};
        EditorView *view = openRemote(QStringLiteral("ftp://bob@127.0.0.1:%1/a.txt").arg(server.port()));
        QVERIFY(view);
        server.writable = false; // the rights changed meanwhile
        view->document()->insert(0, "b");
        QVERIFY(!save());
        QVERIFY(view->document()->isModified());
        QCOMPARE(server.files.value(QStringLiteral("a.txt")), QByteArray("a\n"));
    }

    void sftpThroughTheInstalledProgram()
    {
        QTemporaryDir root;
        QDir(root.path()).mkpath(QStringLiteral("home/anna"));
        test::writeFile(root, "home/anna/config.yaml", "port: 80\n");
        qputenv("WPLUS_SFTP_PROGRAM", QByteArray(FAKE_SFTP_PATH));
        qputenv("FAKE_SFTP_ROOT", root.path().toUtf8());
        qputenv("FAKE_SFTP_PASSWORD", "geheim");
        qputenv("FAKE_SFTP_LOG", m_dir->filePath("sftp.log").toUtf8());
        m_answers = {QStringLiteral("geheim")};
        EditorView *view = openRemote(QStringLiteral("sftp://anna@example.org:2222/home/anna/config.yaml"));
        QVERIFY(view);
        QCOMPARE(contents(view), QByteArray("port: 80\n"));
        QCOMPARE(m_prompts.size(), 1);
        QVERIFY(m_prompts[0].contains(QStringLiteral("anna@example.org's password")));
        QFile log(m_dir->filePath("sftp.log"));
        QVERIFY(log.open(QIODevice::ReadOnly));
        const QByteArray logged = log.readAll();
        QVERIFY2(logged.contains("-P 2222 -b - -- anna@example.org"), logged.constData());
        QVERIFY2(logged.contains("get \"/home/anna/config.yaml\""), logged.constData());
        // Saving uploads; the password of the session is used without asking.
        view->document()->insert(0, "# changed\n");
        QVERIFY(save());
        QCOMPARE(test::readFile(root.filePath("home/anna/config.yaml")), QByteArray("# changed\nport: 80\n"));
        QCOMPARE(m_prompts.size(), 1);
        // A cancelled password: nothing opens, no error box.
        m_answers.clear();
        MainWindow &w = window();
        const int tabs = w.findChildren<EditorView *>().size();
        bool done = false;
        RemoteFiles files(&w);
        files.download(QUrl(QStringLiteral("sftp://anna@example.org/home/anna/config.yaml")), [&](const RemoteFiles::Download &d) {
            QVERIFY(d.localPath.isEmpty());
            QVERIFY(d.error.isEmpty());
            done = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
        QCOMPARE(w.findChildren<EditorView *>().size(), tabs);
        qunsetenv("WPLUS_SFTP_PROGRAM");
    }
};

int main(int argc, char *argv[])
{
    // Started again by fake_sftp as SSH_ASKPASS.
    if (int code = 0; RemoteFiles::runAskpass(argc, argv, &code))
        return code;
    QApplication app(argc, argv);
    TestRemoteFiles test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}

#include "tst_remotefiles.moc"
