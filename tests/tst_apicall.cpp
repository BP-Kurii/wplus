// Call documents of the API menu: the call record with secrets as
// placeholders, the part tabs (Response, Request, HTTP Response/Request Header, Details),
// "Send" with edited parts and "Send again" replacing the answer in the same document, the
// history on disk, API -> Call Details / History, and comparisons with the same part tabs.

#include "app/ApiActions.h"
#include "app/ApiCall.h"
#include "app/ApiHistory.h"
#include "app/ApiSecrets.h"
#include "app/ApiVariables.h"
#include "app/AppSettings.h"
#include "app/ComparePage.h"
#include "app/DocumentPage.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/EditorView.h"

#include <QFile>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QTabBar>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;

namespace {

// Answers /users/<id> with JSON; remembers the request lines and the Authorization headers.
class UserServer : public QObject
{
public:
    QStringList requests;
    QList<QByteArray> authorizations;

    UserServer()
    {
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = m_server.nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
                    *buffer += socket->readAll();
                    if (!buffer->contains("\r\n\r\n"))
                        return;
                    const QList<QByteArray> lines = buffer->left(buffer->indexOf("\r\n\r\n")).split('\n');
                    QByteArray authorization;
                    for (const QByteArray &line : lines)
                        if (line.toLower().startsWith("authorization:"))
                            authorization = line.mid(14).trimmed();
                    const QList<QByteArray> first = lines.first().trimmed().split(' ');
                    requests << QString::fromUtf8(first.value(0) + ' ' + first.value(1));
                    authorizations << authorization;
                    const QByteArray id = first.value(1).mid(7);
                    const QByteArray body = "{\"id\": " + id + ", \"name\": \"" + (id == "1" ? "Anna" : "Bert") + "\"}\n";
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nX-Trace: abc\r\nContent-Length: "
                                  + QByteArray::number(first.value(0) == "HEAD" ? 0 : body.size()) + "\r\nConnection: close\r\n\r\n"
                                  + (first.value(0) == "HEAD" ? QByteArray() : body));
                    socket->disconnectFromHost();
                });
            }
        });
        m_server.listen(QHostAddress::LocalHost);
    }
    QString base() const { return QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort()); }

private:
    QTcpServer m_server;
};

QByteArray textOf(const EditorView *view)
{
    return view->document()->read(0, view->document()->size());
}

} // namespace

class TestApiCall : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow(const std::vector<ApiDefinition> &apis)
    {
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.restoreSession = false;
        values.apiSecretStorage = "session";
        m_settings->setValues(values);
        std::vector<ApiNode> roots;
        for (const ApiDefinition &api : apis)
            roots.push_back(ApiNode::request(api));
        QVERIFY(ApiStore(m_dir->filePath("apis")).save(roots));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(1100, 600);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }
    ApiActions *actions() const { return m_window->findChild<ApiActions *>(); }
    QTabWidget *tabs() const { return m_window->findChild<QTabWidget *>(); }
    QAction *menuAction(const char *name) const
    {
        auto *menu = m_window->findChild<QMenu *>("apiMenu");
        emit menu->aboutToShow();
        return menu->findChild<QAction *>(QLatin1String(name));
    }

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void records()
    {
        ApiDefinition api;
        api.id = "a";
        api.name = "Users";
        ApiRequest request;
        request.method = "POST";
        request.url = "https://h/users?key=K3YVALUE";
        request.headers = {{"Authorization", "Bearer T0KENVALUE"}, {"Content-Type", "application/json"}};
        request.body = "{\"token\": \"T0KENVALUE\"}";
        request.secrets = {"T0KENVALUE", "K3YVALUE", "ab"};
        request.placeholders = {{"T0KENVALUE", "{{token}}"}, {"K3YVALUE", "{{auth.keyValue}}"}};
        ApiResponse response;
        response.status = 201;
        response.reason = "Created";
        response.httpVersion = "HTTP/2";
        response.headers = {{"Content-Type", "application/json"}, {"X-Echo", "T0KENVALUE"}};
        response.body = "{\"echo\": \"T0KENVALUE\", \"ab\": 1}";
        response.elapsedMs = 12;
        const ApiCall call = ApiCall::make(api, request, response, "id=1", {{"id", "1"}}, "Dev");
        QCOMPARE(call.url, QStringLiteral("https://h/users?key={{auth.keyValue}}"));
        const QByteArray header = call.requestHeaderText();
        QVERIFY(header.startsWith("POST https://h/users?key={{auth.keyValue}} HTTP/1.1\n"));
        QVERIFY(header.contains("Authorization: Bearer {{token}}\n"));
        QVERIFY(header.contains("User-Agent: w+\n"));
        QCOMPARE(call.requestBody, QByteArray("{\"token\": \"{{token}}\"}"));
        QCOMPARE(call.requestFormat, QStringLiteral("json"));
        QVERIFY(call.responseHeaderText().startsWith("HTTP/2 201 Created\nContent-Type: application/json\nX-Echo: {{token}}\n"));
        QVERIFY(call.responseBody.contains("{{token}}"));
        QVERIFY(call.responseBody.contains("\"ab\": 1")); // too short to be masked everywhere
        QVERIFY(call.detailsText().contains("201 Created"));
        QVERIFY(call.detailsText().contains("Dev"));
        QCOMPARE(call.placeholders.value("{{token}}"), QStringLiteral("T0KENVALUE"));
        QVERIFY(call.statusSummary().startsWith("201 Created · 12 ms"));

        // In a file: no placeholder values; a long body keeps its start.
        const QJsonObject json = call.toJson(10);
        QVERIFY(!QJsonDocument(json).toJson().contains("T0KENVALUE"));
        const ApiCall back = ApiCall::fromJson(json);
        QVERIFY(back.placeholders.isEmpty());
        QVERIFY(back.truncated);
        QCOMPARE(back.responseBody, call.responseBody.left(10));
        QCOMPARE(back.requestHeaderText(), call.requestHeaderText());
        QCOMPARE(back.values, call.values);
        QCOMPARE(back.time.toSecsSinceEpoch(), call.time.toSecsSinceEpoch());

        // A binary request body is described, not shown.
        request.body = QByteArray("\x00\x01\x02", 3);
        QVERIFY(ApiCall::make(api, request, response, {}, {}, {}).requestBodyBinary);
        // HEAD: the response part shows the headers.
        request.method = "HEAD";
        const ApiCall head = ApiCall::make(api, request, response, {}, {}, {});
        QVERIFY(head.responseText().startsWith("HTTP/2 201"));
        QCOMPARE(head.responseTextFormat(), QStringLiteral("http-headers"));
    }

    void requestHeaderParsing()
    {
        QString method, url, error;
        std::vector<std::pair<QByteArray, QByteArray>> headers;
        QVERIFY(Api::parseRequestHeader("\nput https://h/x HTTP/1.1\r\nA: 1\r\nB: two\r\n  three\r\n\r\nignored: x", &method, &url, &headers, &error));
        QCOMPARE(method, QStringLiteral("PUT"));
        QCOMPARE(url, QStringLiteral("https://h/x"));
        QCOMPARE(headers, (std::vector<std::pair<QByteArray, QByteArray>>{{"A", "1"}, {"B", "two three"}}));
        QVERIFY(!Api::parseRequestHeader("A: 1\n", &method, &url, &headers, &error));
        QVERIFY(error.contains("request line"));
        QVERIFY(!Api::parseRequestHeader("GET https://h\nno header\n", &method, &url, &headers, &error));
        QVERIFY(error.contains("no header"));
    }

    void historyOnDisk()
    {
        QTemporaryDir dir;
        ApiHistory history(dir.filePath("api-history"));
        ApiCall call;
        call.apiId = "users";
        for (int i = 0; i < ApiHistory::kMaxCalls + 5; ++i) {
            call.summary = QString::number(i);
            history.add(call);
        }
        const std::vector<ApiCall> calls = history.calls("users");
        QCOMPARE(int(calls.size()), ApiHistory::kMaxCalls);
        QCOMPARE(calls.front().summary, QString::number(ApiHistory::kMaxCalls + 4)); // newest first
        call.apiId = "../evil";
        history.add(call);
        QVERIFY(QFile::exists(dir.filePath("api-history/.._evil.json")));
        history.clear("users");
        QVERIFY(history.calls("users").empty());
    }

    void pluginsSendRequests()
    {
        // Plugin API 1.46: the menu's requests, sent without windows; a plugin's own.
        UserServer server;
        ApiEnvironments environments;
        environments.environments = {{"dev", "Dev", {{"token", {}, true}}, {}}};
        environments.activeId = "dev";
        QVERIFY(environments.save(m_dir->filePath("api-environments.json")));
        ApiDefinition api;
        api.id = "user";
        api.name = "User";
        api.url = server.base() + "/users/{id}";
        api.headers = {{"Authorization", "Bearer {{token}}"}};
        ApiParameter id;
        id.name = "id";
        id.type = ApiParameter::Type::Integer;
        id.description = "The user";
        api.parameters.push_back(id);
        createWindow({api});
        QVERIFY(m_window->findChild<ApiSecrets *>()->current()->write("env/dev/token", "T0KENVALUE"));

        const std::vector<ApiRequestInfo> list = m_window->apiRequestList();
        QCOMPARE(int(list.size()), 1);
        QCOMPARE(list[0].path, QStringLiteral("User"));
        QCOMPARE(list[0].headers, QStringList{"Authorization: Bearer {{token}}"});
        QCOMPARE(list[0].parameters, QStringList{"id (integer, required): The user"});

        const auto send = [this](const ApiSendRequest &request) {
            std::optional<ApiSendAnswer> answer;
            m_window->sendApiRequest(request, [&answer](const ApiSendAnswer &a) { answer = a; });
            if (!QTest::qWaitFor([&answer] { return answer.has_value(); }, 10000))
                return ApiSendAnswer{false, QStringLiteral("no answer")};
            return *answer;
        };
        ApiSendRequest request;
        request.requestId = "user";
        request.values = {{"id", "1"}};
        ApiSendAnswer answer = send(request);
        QVERIFY2(answer.sent && answer.error.isEmpty(), qPrintable(answer.error));
        QCOMPARE(answer.status, 200);
        QVERIFY(answer.body.contains("Anna"));
        QVERIFY2(answer.headers.contains(QStringLiteral("X-Trace: abc"), Qt::CaseInsensitive), qPrintable(answer.headers.join(" | ")));
        QCOMPARE(server.authorizations.last(), QByteArray("Bearer T0KENVALUE"));
        QCOMPARE(tabs()->count(), 0); // no document, no window
        QCOMPARE(int(actions()->history()->calls("user").size()), 1); // in API > History

        // A request of the plugin's own: {name} from the values, {{variables}} from the
        // environment; secret values come back as their placeholders.
        ApiSendRequest own;
        own.url = server.base() + "/users/{id}?key={{token}}";
        own.values = {{"id", "2"}};
        answer = send(own);
        QVERIFY2(answer.sent, qPrintable(answer.error));
        QCOMPARE(server.requests.last(), QStringLiteral("GET /users/2?key=T0KENVALUE"));
        QVERIFY(!answer.body.contains("T0KENVALUE"));
        QVERIFY(answer.body.contains("{{token}}"));
        QCOMPARE(answer.url, server.base() + "/users/2?key={{token}}");

        // Problems instead of windows.
        own.url = "ftp://x";
        answer = send(own);
        QVERIFY(!answer.sent);
        QVERIFY(!answer.error.isEmpty());
        request.requestId = "gone";
        answer = send(request);
        QVERIFY(!answer.sent);
        QVERIFY(answer.error.contains("gone"));
        own.url = server.base() + "/users/{id}?x={{missing}}";
        answer = send(own);
        QVERIFY(!answer.sent);
        QVERIFY2(answer.error.contains("missing"), qPrintable(answer.error));
        QVERIFY(!m_window->findChild<QMessageBox *>());
    }

    void callDocuments()
    {
        UserServer server;
        ApiEnvironments environments;
        environments.environments = {{"dev", "Dev", {{"token", {}, true}}, {}}};
        environments.activeId = "dev";
        QVERIFY(environments.save(m_dir->filePath("api-environments.json")));
        ApiDefinition api;
        api.id = "user";
        api.name = "User";
        api.url = server.base() + "/users/{id}";
        api.headers = {{"Authorization", "Bearer {{token}}"}};
        ApiParameter id;
        id.name = "id";
        api.parameters.push_back(id);
        createWindow({api});
        QVERIFY(m_window->findChild<ApiSecrets *>()->current()->write("env/dev/token", "T0KENVALUE"));
        QVERIFY(!menuAction("apiCallDetails")->isEnabled()); // no call document yet
        QVERIFY(!menuAction("apiHistory")->isEnabled());

        actions()->runWith("user", {{"id", "1"}});
        QTRY_COMPARE(tabs()->count(), 1);
        DocumentPage *page = m_window->currentPage();
        QVERIFY(page->hasParts());
        QCOMPARE(page->partIds(), ApiCallController::partIds());
        QCOMPARE(page->currentPart(), QStringLiteral("response"));
        QVERIFY(textOf(page->partView("response")).contains("Anna"));
        const QByteArray header = textOf(page->partView("requestHeader"));
        QVERIFY2(header.contains("Authorization: Bearer {{token}}"), header.constData());
        QVERIFY(!header.contains("T0KENVALUE"));
        QVERIFY(textOf(page->partView("responseHeader")).startsWith("HTTP/1.1 200 OK\n"));
        QCOMPARE(page->partView("responseHeader")->format()->formatId(), QStringLiteral("http-headers"));
        QVERIFY(page->partView("details")->document()->isWriteProtected());
        QVERIFY(m_window->findChild<QLabel *>("apiEnvironmentLabel")->text().startsWith("200 OK"));

        // API -> Call Details.
        QVERIFY(menuAction("apiCallDetails")->isEnabled());
        menuAction("apiCallDetails")->trigger();
        QCOMPARE(page->currentPart(), QStringLiteral("details"));
        QCOMPARE(m_window->currentEditor(), page->partView("details")); // the window works on the part shown
        QVERIFY(textOf(page->partView("details")).contains("Dev"));

        // Edit the request line; the part is marked; "Send" sends it with the token filled in.
        Document *edited = page->partView("requestHeader")->document();
        const QByteArray old = textOf(page->partView("requestHeader"));
        edited->replace(0, edited->size(), QByteArray(old).replace("/users/1", "/users/2"));
        QVERIFY(page->partBar()->tabText(3).endsWith(" *"));
        auto *controller = ApiCallController::of(page);
        controller->sendButton()->click();
        QTRY_COMPARE(server.requests.size(), 2);
        QCOMPARE(server.requests.last(), QStringLiteral("GET /users/2"));
        QCOMPARE(server.authorizations.last(), QByteArray("Bearer T0KENVALUE"));
        QTRY_VERIFY(textOf(page->partView("response")).contains("Bert")); // replaced in the same document
        QCOMPARE(tabs()->count(), 1);
        QVERIFY(!page->partBar()->tabText(3).endsWith(" *"));
        QVERIFY(textOf(page->partView("requestHeader")).contains("/users/2"));

        // "Send again": the request as defined, with its parameters.
        controller->sendAgainButton()->click();
        QTRY_COMPARE(server.requests.size(), 3);
        QCOMPARE(server.requests.last(), QStringLiteral("GET /users/1"));
        QTRY_VERIFY(textOf(page->partView("response")).contains("Anna"));
        QCOMPARE(tabs()->count(), 1);

        // A broken request line is reported, nothing sent.
        edited->replace(0, edited->size(), "not a request line\n");
        QTimer::singleShot(0, this, [this] {
            QTRY_VERIFY(QApplication::activeModalWidget());
            QApplication::activeModalWidget()->close();
        });
        controller->sendButton()->click();
        QCOMPARE(server.requests.size(), 3);
        QCOMPARE(page->currentPart(), QStringLiteral("requestHeader"));

        // The history on disk: three calls, no secret.
        const std::vector<ApiCall> calls = actions()->history()->calls("user");
        QCOMPARE(calls.size(), size_t(3));
        QFile file(actions()->history()->fileOf("user"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(!file.readAll().contains("T0KENVALUE"));

        // API -> History: open an old call (read-only, no buttons) ...
        menuAction("apiHistory")->trigger();
        ApiHistoryDialog *dialog = nullptr;
        QTRY_VERIFY((dialog = m_window->findChild<ApiHistoryDialog *>()) && dialog->isVisible());
        QCOMPARE(dialog->list()->topLevelItemCount(), 3);
        dialog->list()->setCurrentItem(dialog->list()->topLevelItem(1)); // the edited call (/users/2)
        dialog->findChild<QPushButton *>("historyOpen")->click();
        QTRY_COMPARE(tabs()->count(), 2);
        DocumentPage *old2 = m_window->currentPage();
        QVERIFY(textOf(old2->partView("response")).contains("Bert"));
        QVERIFY(ApiCallController::of(old2)->sendButton()->isHidden());
        // ... and compare one with the current call: the same part tabs on both sides.
        tabs()->setCurrentWidget(page);
        dialog->findChild<QPushButton *>("historyCompare")->click();
        ComparePage *compare = nullptr;
        QTRY_VERIFY((compare = m_window->findChild<ComparePage *>()));
        QVERIFY(compare->partBar());
        QCOMPARE(compare->partBar()->count(), 5);
        QVERIFY(compare->isFormatted()); // JSON answers are compared formatted
        compare->setCurrentPart(3); // HTTP Request Header
        QVERIFY(compare->left()->document()->read(0, 200).contains("/users/2"));
        // The right side is the current document as it is now: the line edited above.
        QVERIFY(compare->right()->document()->read(0, 200).contains("not a request line"));
        QTRY_VERIFY(compare->result());
        QVERIFY(compare->currentPart() == 3);
        compare->setCurrentPart(0);
        QVERIFY(compare->left()->document()->read(0, 200).contains("Bert"));
    }

    // Every part of a call document has the window's theme, also after switching it
    // (bug 2026-11-17: the parts stayed light in the dark theme).
    void partsHaveTheWindowsTheme()
    {
        UserServer server;
        ApiDefinition api;
        api.id = "user";
        api.name = "User";
        api.url = server.base() + "/users/1";
        createWindow({api});
        AppSettingsValues values = m_settings->values();
        values.theme = QStringLiteral("dark");
        m_settings->setValues(values);
        actions()->runWith("user", {});
        QTRY_COMPARE(tabs()->count(), 1);
        DocumentPage *page = m_window->currentPage();
        for (const QString &id : ApiCallController::partIds()) {
            QVERIFY2(page->partView(id), qPrintable(id));
            QVERIFY2(page->partView(id)->theme().background == EditorTheme::dark().background, qPrintable(id));
        }
        values.theme = QStringLiteral("light");
        m_settings->setValues(values);
        for (const QString &id : ApiCallController::partIds())
            QVERIFY2(page->partView(id)->theme().background == EditorTheme::light().background, qPrintable(id));
    }

    void headAnswers()
    {
        UserServer server;
        ApiDefinition api;
        api.id = "head";
        api.name = "Head";
        api.method = "HEAD";
        api.url = server.base() + "/users/1";
        createWindow({api});
        actions()->runWith("head", {});
        QTRY_COMPARE(tabs()->count(), 1);
        EditorView *response = m_window->currentPage()->partView("response");
        QVERIFY(textOf(response).startsWith("HTTP/1.1 200 OK\n"));
        // Qt hands the header names over in lower case.
        QVERIFY2(textOf(response).toLower().contains("x-trace: abc"), textOf(response).constData());
        QCOMPARE(response->format()->formatId(), QStringLiteral("http-headers"));
    }
};

QTEST_MAIN(TestApiCall)
#include "tst_apicall.moc"
