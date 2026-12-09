// Passing values on: the JSONPath and XPath subsets, extract rules
// (JSONPath, XPath, header, regex; lifetimes), the file format, stale variables, and a
// request that needs a login first (run quietly, again after the token expired, loops
// refused, values kept in the session or the environment).

#include "app/ApiActions.h"
#include "app/ApiRunPanel.h"
#include "app/ApiExtract.h"
#include "app/ApiSecrets.h"
#include "app/ApiVariables.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "core/ValuePath.h"
#include "editor/EditorView.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QTabWidget>
#include <QTreeWidget>
#include <QPushButton>
#include <QMenu>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

namespace {

QJsonValue json(const char *text)
{
    const QJsonDocument d = QJsonDocument::fromJson(text);
    return d.isObject() ? QJsonValue(d.object()) : QJsonValue(d.array());
}

QStringList texts(const QList<QJsonValue> &values)
{
    QStringList list;
    for (const QJsonValue &v : values)
        list << (v.isString() ? v.toString() : v.isDouble() ? QString::number(v.toDouble()) : QStringLiteral("?"));
    return list;
}

// /login gives a new token each time; /data wants the newest one.
class LoginServer : public QObject
{
public:
    QStringList paths;
    int logins = 0;

    LoginServer()
    {
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = m_server.nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
                    *buffer += socket->readAll();
                    const qsizetype end = buffer->indexOf("\r\n\r\n");
                    if (end < 0)
                        return;
                    const QList<QByteArray> lines = buffer->left(end).split('\n');
                    QByteArray authorization;
                    for (const QByteArray &line : lines)
                        if (line.toLower().startsWith("authorization:"))
                            authorization = line.mid(14).trimmed();
                    const QByteArray path = lines.first().split(' ').value(1);
                    paths << QString::fromUtf8(path);
                    QByteArray status = "200 OK";
                    QByteArray body;
                    if (path == "/login") {
                        ++logins;
                        body = "{\"access_token\": \"tok-" + QByteArray::number(logins) + "\", \"expires_in\": 60}";
                    } else if (authorization == "Bearer tok-" + QByteArray::number(logins)) {
                        body = "{\"data\": [1, 2]}";
                    } else {
                        status = "401 Unauthorized";
                        body = "{}";
                    }
                    socket->write("HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nX-Request-Id: r-42\r\nContent-Length: "
                                  + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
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

} // namespace

class TestApiExtract : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow(const std::vector<ApiDefinition> &apis)
    {
        std::vector<ApiNode> roots;
        for (const ApiDefinition &api : apis)
            roots.push_back(ApiNode::request(api));
        createWindowWith(roots);
    }
    void createWindowWith(const std::vector<ApiNode> &roots)
    {
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.restoreSession = false;
        values.apiSecretStorage = "session";
        m_settings->setValues(values);
        QVERIFY(ApiStore(m_dir->filePath("apis")).save(roots));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }
    ApiActions *actions() const { return m_window->findChild<ApiActions *>(); }
    QTabWidget *tabs() const { return m_window->findChild<QTabWidget *>(); }

    static ApiDefinition login(const QString &base, ApiExtract::Target target = ApiExtract::Target::Session)
    {
        ApiDefinition api;
        api.id = "login";
        api.name = "Login";
        api.method = "POST";
        api.url = base + "/login";
        api.extracts = {{ApiExtract::Source::JsonPath, "$.access_token", "token", target, true, "$.expires_in"}};
        return api;
    }
    static ApiDefinition data(const QString &base)
    {
        ApiDefinition api;
        api.id = "data";
        api.name = "Data";
        api.url = base + "/data";
        api.headers = {{"Authorization", "Bearer {{token}}"}};
        api.needs = "login";
        return api;
    }

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void jsonPath()
    {
        const QJsonValue doc = json(R"({"a": {"b": [ {"c": "x"}, {"c": "y", "d": 5} ]}, "e f": "space", "c": "top"})");
        QCOMPARE(texts(JsonPath::select(doc, "$.a.b[0].c")), QStringList{"x"});
        QCOMPARE(texts(JsonPath::select(doc, "$.a.b[-1].c")), QStringList{"y"});
        QCOMPARE(texts(JsonPath::select(doc, "$.a.b[*].c")), (QStringList{"x", "y"}));
        QCOMPARE(texts(JsonPath::select(doc, "$['e f']")), QStringList{"space"});
        QCOMPARE(texts(JsonPath::select(doc, "$..c")), (QStringList{"top", "x", "y"})); // each level before the ones below
        QCOMPARE(texts(JsonPath::select(doc, "$..d")), QStringList{"5"});
        QCOMPARE(JsonPath::select(doc, "$.a.*").size(), 1);
        QVERIFY(JsonPath::select(doc, "$.missing").isEmpty());
        QString error;
        QVERIFY(JsonPath::select(doc, "a.b", &error).isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(JsonPath::select(doc, "$.a[", &error).isEmpty());
        bool found = false;
        QCOMPARE(JsonPath::selectText(R"({"n": 3, "f": 1.5, "t": true, "o": {"k": 1}})", "$.n", &found), QStringLiteral("3"));
        QVERIFY(found);
        QCOMPARE(JsonPath::selectText(R"({"f": 1.5})", "$.f"), QStringLiteral("1.5"));
        QCOMPARE(JsonPath::selectText(R"({"t": true})", "$.t"), QStringLiteral("true"));
        QCOMPARE(JsonPath::selectText(R"({"o": {"k": 1}})", "$.o"), QStringLiteral("{\"k\":1}"));
        QCOMPARE(JsonPath::selectText(R"([10, 20])", "$[1]"), QStringLiteral("20"));
        JsonPath::selectText("not json", "$", &found, &error);
        QVERIFY(!found && error.contains("JSON"));
    }

    void xPath()
    {
        const QByteArray xml = "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"urn:x\"><s:Body><login id=\"7\"><token>abc</token>"
                               "<token kind=\"refresh\">def</token></login></s:Body></s:Envelope>";
        QCOMPARE(XPath::select(xml, "//token"), (QStringList{"abc", "def"}));
        QCOMPARE(XPath::select(xml, "//token[2]"), QStringList{"def"});
        QCOMPARE(XPath::select(xml, "//token[@kind='refresh']"), QStringList{"def"});
        QCOMPARE(XPath::select(xml, "/s:Envelope/Body/login/@id"), QStringList{"7"});
        QCOMPARE(XPath::select(xml, "/Envelope/*/login/token/text()"), (QStringList{"abc", "def"}));
        QCOMPARE(XPath::select(xml, "//login"), QStringList{"abcdef"});
        QVERIFY(XPath::select(xml, "/login").isEmpty()); // not the root
        QString error;
        QVERIFY(XPath::select(xml, "token", &error).isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(XPath::select("<a><b>", "//b", &error).isEmpty());
        QVERIFY(error.contains("XML"));
    }

    void rules()
    {
        ApiResponse response;
        response.headers = {{"x-request-id", "r-42"}};
        response.body = R"({"access_token": "abc", "expires_in": 120, "message": "id=77 ok"})";
        const QDateTime now = QDateTime::fromString("2026-11-12T10:00:00Z", Qt::ISODate);
        const std::vector<ApiExtract> rules{{ApiExtract::Source::JsonPath, "$.access_token", "token", {}, true, "$.expires_in"},
                                            {ApiExtract::Source::Header, "X-Request-Id", "request", {}, false, "30"},
                                            {ApiExtract::Source::Regex, "id=(\\d+)", "id", {}, false, {}},
                                            {ApiExtract::Source::JsonPath, "$.missing", "missing", {}, false, {}},
                                            {ApiExtract::Source::JsonPath, "$.message", "noLifetime", {}, false, "$.nope"}};
        QStringList problems;
        const std::vector<Api::Extracted> values = Api::extract(rules, response, now, &problems);
        QCOMPARE(values.size(), size_t(4));
        QCOMPARE(values[0].value, QStringLiteral("abc"));
        QCOMPARE(values[0].expires, now.addSecs(120));
        QCOMPARE(values[1].value, QStringLiteral("r-42")); // header names in any case
        QCOMPARE(values[1].expires, now.addSecs(30));
        QCOMPARE(values[2].value, QStringLiteral("77"));
        QVERIFY(!values[2].expires.isValid());
        QVERIFY(!values[3].expires.isValid());
        QCOMPARE(problems.size(), 2); // nothing for $.missing; no lifetime from $.nope
        QCOMPARE(Api::producedVariables(ApiDefinition{.extracts = rules}).size(), 5);

        QVERIFY(Api::validateExtracts(rules).isEmpty());
        QCOMPARE(Api::validateExtracts({{ApiExtract::Source::JsonPath, "access_token", "t", {}, true, {}}}).size(), 1);
        QCOMPARE(Api::validateExtracts({{ApiExtract::Source::Regex, "(", "t", {}, true, {}}}).size(), 1);
        QCOMPARE(Api::validateExtracts({{ApiExtract::Source::Header, "X", "9x", {}, true, "soon"}}).size(), 2);
    }

    void fileFormatAndStaleness()
    {
        QTemporaryDir dir;
        ApiDefinition d = data("https://h");
        d.extracts = {{ApiExtract::Source::XPath, "//id", "id", ApiExtract::Target::Environment, false, "60"}};
        QVERIFY(ApiStore(dir.filePath("apis")).save({ApiNode::request(d)}));
        QCOMPARE(ApiStore(dir.filePath("apis")).requests().front(), d);

        const QDateTime now = QDateTime::currentDateTimeUtc();
        ApiEnvironments environments;
        environments.globals = {{"plain", "v", false, {}}, {"empty", "", false, {}}, {"old", "v", false, now.addSecs(-1)},
                                {"secret", {}, true, now.addSecs(60)}};
        QCOMPARE(ApiEnvironments::fromJson(environments.toJson()).globals[2].expires.toSecsSinceEpoch(), now.addSecs(-1).toSecsSinceEpoch());
        const std::vector<ApiVariable> session{{"token", "s", true, now.addSecs(60)}};
        const auto layers = Api::layersFor({}, environments, &session);
        MemorySecretStore store;
        QVERIFY(!Api::isStale(layers, "plain", &store, now));
        QVERIFY(Api::isStale(layers, "empty", &store, now));
        QVERIFY(Api::isStale(layers, "old", &store, now));
        QVERIFY(Api::isStale(layers, "secret", &store, now)); // not stored
        QVERIFY(store.write("global/secret", "x"));
        QVERIFY(!Api::isStale(layers, "secret", &store, now));
        QVERIFY(Api::isStale(layers, "nothing", &store, now));
        QVERIFY(!Api::isStale(layers, "token", &store, now)); // the session's, inline
        QVERIFY(Api::isStale(layers, "token", &store, now.addSecs(61)));
        // The session's secret value is used (and masked) without the store.
        ApiDefinition r;
        r.url = "https://h/{{token}}";
        const Api::Resolved resolved = Api::resolve(r, layers, nullptr);
        QCOMPARE(resolved.definition.url, QStringLiteral("https://h/s"));
        QCOMPARE(resolved.secretNames.value("s"), QStringLiteral("{{token}}"));
        QVERIFY(!Api::usesSecrets(r, layers));
    }

    void loginFirst()
    {
        LoginServer server;
        createWindow({login(server.base()), data(server.base())});
        QDateTime clock = QDateTime::currentDateTimeUtc();
        actions()->now = [&clock] { return clock; };

        actions()->runWith("data", {});
        QTRY_COMPARE(tabs()->count(), 1); // the login made no document of its own
        QCOMPARE(server.paths, (QStringList{"/login", "/data"}));
        QVERIFY(m_window->currentEditor()->document()->read(0, 100).contains("\"data\""));
        QCOMPARE(actions()->sessionVariables().size(), size_t(1));
        QCOMPARE(actions()->sessionVariables().front().value, QStringLiteral("tok-1"));
        QCOMPARE(actions()->sessionVariables().front().expires, clock.addSecs(60));

        // Still valid: no login.
        actions()->runWith("data", {});
        QTRY_COMPARE(server.paths.size(), 3);
        QCOMPARE(server.paths.last(), QStringLiteral("/data"));
        // Expired: the login runs again first.
        clock = clock.addSecs(61);
        actions()->runWith("data", {});
        QTRY_COMPARE(server.paths.size(), 5);
        QCOMPARE(server.paths.mid(3), (QStringList{"/login", "/data"}));
        QTRY_COMPARE(actions()->sessionVariables().front().value, QStringLiteral("tok-2"));
        QVERIFY(!m_window->findChild<QMessageBox *>("apiErrorBox"));
    }

    // a whole group, one request after another; the token taken from the login goes
    // to the next request; problems are results, not windows; a click opens a call.
    void groupRunsOneAfterAnother()
    {
        LoginServer server;
        ApiDefinition withParameter;
        withParameter.id = "item";
        withParameter.name = "Item";
        withParameter.url = server.base() + "/item/{id}";
        ApiParameter id;
        id.name = "id";
        withParameter.parameters = {id}; // required, no value yet: skipped
        ApiDefinition unknown;
        unknown.id = "nope";
        unknown.name = "Unknown variable";
        unknown.url = server.base() + "/{{nope}}";
        ApiDefinition refused;
        refused.id = "refused";
        refused.name = "Refused";
        refused.url = server.base() + "/data"; // without the token: 401
        ApiDefinition dataOnly = data(server.base());
        dataOnly.needs.clear(); // the login runs as the first request of the group
        ApiNode inner = ApiNode::makeGroup("Inner", {ApiNode::request(withParameter), ApiNode::request(unknown)}, "inner");
        createWindowWith({ApiNode::makeGroup("Shop", {ApiNode::request(login(server.base())), ApiNode::request(dataOnly), inner,
                                                      ApiNode::request(refused)},
                                             "shop")});
        emit m_window->findChild<QMenu *>("apiMenu")->aboutToShow(); // the menu is filled when it opens
        auto *run = m_window->findChild<QAction *>("apiRunGroup:shop");
        QVERIFY(run);
        QVERIFY(run->text().contains("5"));
        QVERIFY(m_window->findChild<QAction *>("apiRunGroup:inner")); // sub-groups too
        const int tabsBefore = tabs()->count();
        run->trigger();
        ApiRunPanel *panel = nullptr;
        QTRY_VERIFY((panel = m_window->findChild<ApiRunPanel *>()));
        QVERIFY(panel->isVisible());
        QCOMPARE(panel->rowCount(), 5);
        QTRY_VERIFY(!actions()->isRunningGroup());
        QTreeWidget *list = panel->list();
        const auto status = [list](int row) { return list->topLevelItem(row)->text(1); };
        QCOMPARE(status(0), QStringLiteral("200 OK"));
        QCOMPARE(status(1), QStringLiteral("200 OK")); // with the token of the login
        QCOMPARE(status(2), QStringLiteral("skipped"));
        QVERIFY(list->topLevelItem(2)->text(4).contains("id"));
        QCOMPARE(status(3), QStringLiteral("failed"));
        QVERIFY(list->topLevelItem(3)->text(4).contains("nope"));
        QCOMPARE(status(4), QStringLiteral("401 Unauthorized"));
        QVERIFY(panel->summary().contains("2 OK"));
        QVERIFY(panel->summary().contains("2 failed"));
        QVERIFY(panel->summary().contains("1 skipped"));
        QCOMPARE(tabs()->count(), tabsBefore); // no documents while it runs
        QVERIFY(!m_window->findChild<QMessageBox *>("apiErrorBox"));
        QCOMPARE(server.paths, (QStringList{"/login", "/data", "/data"}));

        // A double click opens the call of the second request.
        emit list->itemActivated(list->topLevelItem(1), 0);
        QTRY_COMPARE(tabs()->count(), tabsBefore + 1);
        QVERIFY(m_window->currentEditor()->document()->read(0, 100).contains("\"data\""));

        // Again, and stopped after the first request.
        server.paths.clear();
        panel->findChild<QPushButton *>("apiRunAgain")->click();
        QVERIFY(actions()->isRunningGroup());
        panel->findChild<QPushButton *>("apiRunStop")->click();
        QTRY_VERIFY(!actions()->isRunningGroup());
        QCOMPARE(server.paths, QStringList{"/login"});
        QCOMPARE(status(1), QStringLiteral("not run"));
    }

    void valuesInTheEnvironment()
    {
        LoginServer server;
        ApiEnvironments environments;
        environments.environments = {{"dev", "Dev", {}, {}}};
        environments.activeId = "dev";
        QVERIFY(environments.save(m_dir->filePath("api-environments.json")));
        createWindow({login(server.base(), ApiExtract::Target::Environment), data(server.base())});
        actions()->runWith("data", {});
        QTRY_COMPARE(tabs()->count(), 1);
        // Stored as a secret of the environment, with its expiry; no value in the file.
        const ApiEnvironments saved = ApiEnvironments::load(m_dir->filePath("api-environments.json"));
        QCOMPARE(saved.environments[0].variables.size(), size_t(1));
        QVERIFY(saved.environments[0].variables[0].secret);
        QVERIFY(saved.environments[0].variables[0].expires.isValid());
        QCOMPARE(m_window->findChild<ApiSecrets *>()->current()->read("env/dev/token").value_or(QString()), QStringLiteral("tok-1"));
        QVERIFY(actions()->sessionVariables().empty());
    }

    void loopsAreRefused()
    {
        LoginServer server;
        ApiDefinition a = data(server.base());
        a.id = "a";
        a.needs = "b";
        a.extracts = {{ApiExtract::Source::JsonPath, "$.x", "x", {}, false, {}}};
        a.headers = {{"X", "{{y}}"}};
        ApiDefinition b = a;
        b.id = "b";
        b.needs = "a";
        b.extracts = {{ApiExtract::Source::JsonPath, "$.y", "y", {}, false, {}}};
        b.headers = {{"X", "{{x}}"}};
        createWindow({a, b});
        actions()->runWith("a", {});
        QMessageBox *box = nullptr;
        QTRY_VERIFY((box = m_window->findChild<QMessageBox *>("apiErrorBox")) && box->isVisible());
        QVERIFY(box->text().contains("loop"));
        QVERIFY(server.paths.isEmpty());
    }
};

QTEST_MAIN(TestApiExtract)
#include "tst_apiextract.moc"
