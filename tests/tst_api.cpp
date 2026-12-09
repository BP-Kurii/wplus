// The API menu: definitions and their file, checking parameter values, building
// requests, and the whole flow against a small HTTP server on localhost: response in a new
// document with the right format, the next call compared with it, errors with a diagnosis.

#include "TestUtil.h"
#include "app/ApiActions.h"
#include "app/ApiClient.h"
#include "app/ApiDefinitions.h"
#include "app/ApiDialogs.h"
#include "app/ApiEnvironmentDialogs.h"
#include "app/ApiSecrets.h"
#include "app/PreferencesDialog.h"
#include "app/ApiVariables.h"
#include "app/AppSettings.h"
#include "app/ComparePage.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QLineEdit>
#include <QDialogButtonBox>
#include <QLabel>
#include <QListWidget>
#include <QTableWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QDir>
#include <QTreeWidget>
#include <QSet>
#include <QtTest>
#include <wplus/PluginApi.h>

using namespace wplus;

namespace {

// A tiny HTTP/1.1 server: answers by path, remembers the requests.
class TestServer : public QObject
{
public:
    QStringList requests; // "GET /users/1?x=y"
    QByteArray lastBody;
    QList<QByteArray> lastHeaders;

    TestServer()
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
                    qsizetype length = 0;
                    for (const QByteArray &line : lines)
                        if (line.toLower().startsWith("content-length:"))
                            length = line.mid(15).trimmed().toLongLong();
                    if (buffer->size() < end + 4 + length)
                        return;
                    lastHeaders = lines;
                    lastBody = buffer->mid(end + 4, length);
                    const QList<QByteArray> first = lines.first().trimmed().split(' ');
                    requests << QString::fromUtf8(first.value(0) + ' ' + first.value(1));
                    socket->write(answer(first.value(0), first.value(1)));
                    socket->disconnectFromHost();
                });
            }
        });
        m_server.listen(QHostAddress::LocalHost);
    }
    QString base() const { return QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort()); }

private:
    static QByteArray response(int status, const QByteArray &reason, const QByteArray &type, const QByteArray &body)
    {
        return "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason + "\r\nContent-Type: " + type
               + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    }
    QByteArray answer(const QByteArray &method, const QByteArray &path) const
    {
        if (path.startsWith("/users/")) {
            const QByteArray id = path.mid(7).split('?').first();
            return response(200, "OK", "application/json",
                            "{\"id\": " + id + ", \"name\": \"" + (id == "1" ? "Anna" : "Bert") + "\", \"active\": true}\n");
        }
        if (path.startsWith("/xml"))
            return response(200, "OK", "application/xml; charset=utf-8", "<user id=\"1\"><name>Anna</name></user>\n");
        if (path.startsWith("/latin1"))
            return response(200, "OK", "text/plain; charset=iso-8859-1", "M\xFCller\n");
        if (method == "POST")
            return response(201, "Created", "application/json", "{\"created\": true}\n");
        return response(404, "Not Found", "text/plain", "no such thing\n");
    }
    QTcpServer m_server;
};

ApiDefinition userApi(const QString &base)
{
    ApiDefinition api;
    api.id = QStringLiteral("users");
    api.name = QStringLiteral("Get user");
    api.url = base + QStringLiteral("/users/{id}");
    ApiParameter id;
    id.name = QStringLiteral("id");
    id.type = ApiParameter::Type::Integer;
    api.parameters.push_back(id);
    return api;
}

} // namespace

class TestApi : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow(const std::vector<ApiDefinition> &apis)
    {
        m_window.reset();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.restoreSession = false;
        values.apiSecretStorage = QStringLiteral("session"); // never the real keychain in tests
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
    QTabWidget *tabs() const { return m_window->findChild<QTabWidget *>(); }
    QAction *apiAction(const QString &id) const
    {
        auto *menu = m_window->findChild<QMenu *>("apiMenu");
        emit menu->aboutToShow();
        return menu->findChild<QAction *>(QStringLiteral("api:") + id);
    }
    // Triggers the API and fills its parameter window.
    void call(const QString &id, const QMap<QString, QString> &values)
    {
        apiAction(id)->trigger();
        if (values.isEmpty())
            return;
        ApiParametersDialog *dialog = nullptr;
        QTRY_VERIFY((dialog = m_window->findChild<ApiParametersDialog *>()) && dialog->isVisible());
        for (auto it = values.cbegin(); it != values.cend(); ++it)
            qobject_cast<QLineEdit *>(dialog->field(it.key()))->setText(it.value());
        dialog->accept();
    }
    static QByteArray text(const Document *document) { return document->read(0, document->size()); }

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    // ---------------------------------------------------------------- definitions

    // one file per top-level entry; groups nest in their file.
    void filesPerTopLevelEntry()
    {
        ApiDefinition one = userApi("https://example.org");
        one.id = "one";
        one.name = "Api 1";
        one.headers = {{"Authorization", "Bearer x"}};
        one.parameters.front().pattern = "\\d+";
        ApiDefinition two = one;
        two.id = "two";
        two.name = "Api 2";
        ApiDefinition three = one;
        three.id = "three";
        three.name = "Api 3";
        ApiDefinition four = one;
        four.id = "four";
        four.name = "Api 4";
        ApiDefinition five = one;
        five.id = "five";
        five.name = "api5";
        std::vector<ApiNode> roots{
            ApiNode::makeGroup("api-Gruppe1", {ApiNode::request(one), ApiNode::makeGroup("Api-Untergruppe", {ApiNode::request(two), ApiNode::request(three)}, "sub")}, "g1"),
            ApiNode::makeGroup("api-Gruppe2", {ApiNode::request(four)}, "g2"),
            ApiNode::request(five),
        };
        const QString folder = m_dir->filePath("apis");
        ApiStore store(folder);
        QVERIFY(store.roots().empty()); // no folder yet
        QVERIFY(store.save(roots));
        QCOMPARE(QDir(folder).entryList({"*.json"}, QDir::Files, QDir::Name),
                 (QStringList{"api-gruppe1.json", "api-gruppe2.json", "api5.json"}));
        ApiStore reread(folder);
        QCOMPARE(reread.roots(), roots); // in menu order, with the nested group
        QCOMPARE(reread.requests().size(), size_t(5));
        QVERIFY(reread.find("three"));

        // Renaming a top-level entry renames its file; deleting one removes its file.
        roots[1].api.name = "Größere Gruppe";
        roots.pop_back();
        QVERIFY(reread.save(roots));
        QCOMPARE(QDir(folder).entryList({"*.json"}, QDir::Files, QDir::Name),
                 (QStringList{"api-gruppe1.json", "groessere-gruppe.json"}));
        // Moving entries changes the order kept in the files.
        std::swap(roots[0], roots[1]);
        QVERIFY(reread.save(roots));
        QCOMPARE(ApiStore(folder).roots().front().name(), QStringLiteral("Größere Gruppe"));

        // A broken file is reported and left alone; a copied file gets new ids.
        test::writeFile(*m_dir, "apis/broken.json", "{ not json");
        QFile::copy(QDir(folder).filePath("api-gruppe1.json"), QDir(folder).filePath("zz-copy.json"));
        ApiStore withProblems(folder);
        QCOMPARE(withProblems.roots().size(), size_t(3));
        QCOMPARE(withProblems.problems().size(), 1);
        QVERIFY(withProblems.problems().front().startsWith("broken.json"));
        QSet<QString> ids;
        for (const ApiDefinition &d : withProblems.requests())
            ids.insert(d.id);
        QCOMPARE(ids.size(), int(withProblems.requests().size())); // unique again
        QVERIFY(withProblems.save(withProblems.roots()));
        QVERIFY(QFile::exists(QDir(folder).filePath("broken.json"))); // never deleted or overwritten

        // Same names: "-2".
        QCOMPARE(ApiStore::fileNameFor("Api 5", {"api-5.json"}), QStringLiteral("api-5-2.json"));
        QCOMPARE(ApiStore::fileNameFor("  ../Ä/b?c  ", {}), QStringLiteral("ae-b-c.json"));
    }

    void importAndExport()
    {
        const ApiNode group = ApiNode::makeGroup("Shop", {ApiNode::request(userApi("https://shop.example"))}, "shop");
        QVERIFY(ApiStore::exportTo(m_dir->filePath("shop.json"), group));
        // Imported again next to itself: new ids.
        const auto imported = ApiStore::importFrom(m_dir->filePath("shop.json"), {group});
        QCOMPARE(imported.size(), size_t(1));
        QVERIFY(imported.front().group);
        QVERIFY(imported.front().id() != group.id());
        QVERIFY(imported.front().children.front().id() != group.children.front().id());
        QCOMPARE(imported.front().children.front().api.url, QStringLiteral("https://shop.example/users/{id}"));
        // The list of the first version can be imported too.
        test::writeFile(*m_dir, "v1.json", Api::toJson({userApi("https://old.example")}));
        QCOMPARE(ApiStore::importFrom(m_dir->filePath("v1.json"), {}).size(), size_t(1));
        QString error;
        test::writeFile(*m_dir, "other.json", "{\"something\": 1}");
        QVERIFY(ApiStore::importFrom(m_dir->filePath("other.json"), {}, &error).empty());
        QVERIFY(!error.isEmpty());
    }

    void firstVersionFileIsSplit()
    {
        const QByteArray v1 = Api::toJson({userApi("https://a.example"), userApi("https://b.example")});
        test::writeFile(*m_dir, "apis.json", v1);
        ApiStore store(m_dir->filePath("apis"), m_dir->filePath("apis.json"));
        QCOMPARE(store.roots().size(), size_t(2)); // split into top-level entries
        QVERIFY(!QFile::exists(m_dir->filePath("apis.json")));
        QVERIFY(QFile::exists(m_dir->filePath("apis.json.bak"))); // kept
        QCOMPARE(QDir(m_dir->filePath("apis")).entryList({"*.json"}).size(), 2);
        QCOMPARE(ApiStore(m_dir->filePath("apis"), m_dir->filePath("apis.json")).roots().size(), size_t(2)); // only once
    }

    void validation()
    {
        ApiDefinition api = userApi("https://example.org");
        QVERIFY(Api::validate(api).isEmpty());
        api.url = "ftp://example.org";
        api.name.clear();
        api.parameters.push_back(api.parameters.front()); // twice
        api.parameters.back().pattern = "([";
        QCOMPARE(Api::validate(api).size(), 4); // URL, name, twice, pattern

        ApiParameter number;
        number.type = ApiParameter::Type::Integer;
        QVERIFY(Api::checkValue(number, "42").isEmpty());
        QVERIFY(!Api::checkValue(number, "4.2").isEmpty());
        QVERIFY(!Api::checkValue(number, "").isEmpty()); // required
        number.required = false;
        QVERIFY(Api::checkValue(number, "").isEmpty());
        ApiParameter decimal;
        decimal.type = ApiParameter::Type::Number;
        QVERIFY(Api::checkValue(decimal, "-1.5e3").isEmpty());
        QVERIFY(!Api::checkValue(decimal, "1,5").isEmpty());
        ApiParameter code;
        code.pattern = "[A-Z]{3}";
        QVERIFY(Api::checkValue(code, "EUR").isEmpty());
        QVERIFY(!Api::checkValue(code, "EURO").isEmpty()); // the whole value must match
        ApiParameter flag;
        flag.type = ApiParameter::Type::Boolean;
        QVERIFY(Api::checkValue(flag, "true").isEmpty());
        QVERIFY(!Api::checkValue(flag, "yes").isEmpty());
    }

    void buildingRequests()
    {
        ApiDefinition api;
        api.method = "POST";
        api.url = "https://example.org/users/{id}/notes?lang=de";
        api.headers = {{"Authorization", "Bearer {token}"}};
        api.body = "{\"text\": \"{text}\", \"count\": {count}}";
        ApiParameter id{"id"};
        ApiParameter token{"token"};
        ApiParameter text{"text"};
        ApiParameter count{"count", ApiParameter::Type::Integer};
        ApiParameter filter{"filter"};
        filter.required = false;
        ApiParameter page{"page", ApiParameter::Type::Integer, false};
        api.parameters = {id, token, text, count, filter, page};
        const ApiRequest request = Api::build(api, {{"id", "a b/c"}, {"token", "secret"}, {"text", "say \"hi\""}, {"count", "3"},
                                                   {"filter", "x&y"}});
        QCOMPARE(request.url, QStringLiteral("https://example.org/users/a%20b%2Fc/notes?lang=de&filter=x%26y")); // encoded; unused as query
        QCOMPARE(request.headers.front().second, QByteArray("Bearer secret"));
        QCOMPARE(request.body, QByteArray("{\"text\": \"say \\\"hi\\\"\", \"count\": 3}")); // JSON-escaped text
        QCOMPARE(request.headers.back().first, QByteArray("Content-Type"));
        // GET has no body.
        api.method = "GET";
        QVERIFY(Api::build(api, {}).body.isEmpty());

        QCOMPARE(Api::formatOf("application/json; charset=utf-8", "{}"), QStringLiteral("json"));
        QCOMPARE(Api::formatOf("application/problem+json", "{}"), QStringLiteral("json"));
        QCOMPARE(Api::formatOf("text/html", "<p>"), QStringLiteral("html"));
        QCOMPARE(Api::formatOf("application/xml", ""), QStringLiteral("xml"));
        QCOMPARE(Api::formatOf("text/plain", "  [1, 2]"), QStringLiteral("json")); // by the content
        QCOMPARE(Api::formatOf("", "<!DOCTYPE html><html>"), QStringLiteral("html"));
        QCOMPARE(Api::formatOf("text/plain", "hello"), QString());
    }

    // ---------------------------------------------------------------- the menu and requests

    void responsesOpenAndCompare()
    {
        TestServer server;
        createWindow({userApi(server.base())});
        auto *menu = m_window->findChild<QMenu *>("apiMenu");
        QStringList titles;
        for (QAction *a : m_window->menuBar()->actions())
            titles << a->text();
        QCOMPARE(titles.indexOf("AP&I") + 1, titles.indexOf("&Plugins"));
        emit menu->aboutToShow();
        QVERIFY(menu->findChild<QAction *>("manageApis"));
        QVERIFY(apiAction("users"));

        call("users", {{"id", "1"}});
        QTRY_COMPARE(tabs()->count(), 1);
        EditorView *first = m_window->currentEditor();
        QVERIFY(text(first->document()).contains("\"Anna\""));
        QCOMPARE(first->document()->displayName(), QStringLiteral("Get user (id=1)"));
        QVERIFY(first->format() && first->format()->formatId() == "json"); // JSON chosen
        QVERIFY(!first->document()->isModified()); // closing it does not ask
        QCOMPARE(server.requests.last(), QStringLiteral("GET /users/1"));

        // The same API again: compared with the open answer.
        call("users", {{"id", "2"}});
        QTRY_VERIFY(qobject_cast<ComparePage *>(tabs()->currentWidget()));
        auto *page = qobject_cast<ComparePage *>(tabs()->currentWidget());
        QCOMPARE(page->document(true), first->document());
        QVERIFY(text(page->document(false)).contains("\"Bert\""));
        QTRY_VERIFY(page->result());
        QCOMPARE(page->result()->differenceCount(), 1);
        QCOMPARE(tabs()->count(), 2);
        // The parameter window remembers the last values.
        apiAction("users")->trigger();
        ApiParametersDialog *dialog = nullptr;
        QTRY_VERIFY((dialog = m_window->findChild<ApiParametersDialog *>()));
        QCOMPARE(qobject_cast<QLineEdit *>(dialog->field("id"))->text(), QStringLiteral("2"));
        qobject_cast<QLineEdit *>(dialog->field("id"))->setText("x"); // not a number
        QVERIFY(!dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->isEnabled());
        qobject_cast<QLineEdit *>(dialog->field("id"))->setText("3");
        QPointer<ComparePage> old(page);
        dialog->accept();
        // A third call: the old comparison makes room for a new one.
        QTRY_VERIFY(!old);
        QTRY_VERIFY(qobject_cast<ComparePage *>(tabs()->currentWidget()));
        QCOMPARE(tabs()->count(), 2);
        QCOMPARE(server.requests.last(), QStringLiteral("GET /users/3"));
    }

    void formatsAndCharsets()
    {
        TestServer server;
        ApiDefinition xml;
        xml.id = "xml";
        xml.name = "XML";
        xml.url = server.base() + "/xml";
        ApiDefinition latin;
        latin.id = "latin";
        latin.name = "Latin";
        latin.url = server.base() + "/latin1";
        ApiDefinition post;
        post.id = "post";
        post.name = "Create";
        post.method = "POST";
        post.url = server.base() + "/create";
        post.body = "{\"name\": \"{name}\"}";
        ApiParameter name{"name"};
        post.parameters = {name};
        createWindow({xml, latin, post});

        call("xml", {});
        QTRY_COMPARE(tabs()->count(), 1);
        QCOMPARE(m_window->currentEditor()->format()->formatId(), QStringLiteral("xml"));

        call("latin", {});
        QTRY_COMPARE(tabs()->count(), 2);
        QCOMPARE(text(m_window->currentEditor()->document()), QByteArray("M\xC3\xBCller\n")); // ISO-8859-1 became UTF-8

        call("post", {{"name", "O\"Neil"}});
        QTRY_COMPARE(tabs()->count(), 3);
        QCOMPARE(server.requests.last(), QStringLiteral("POST /create"));
        QCOMPARE(server.lastBody, QByteArray("{\"name\": \"O\\\"Neil\"}"));
        QVERIFY(text(m_window->currentEditor()->document()).contains("created"));
    }

    void errorsShowADiagnosis()
    {
        TestServer server;
        ApiDefinition missing;
        missing.id = "missing";
        missing.name = "Missing";
        missing.url = server.base() + "/nothing";
        ApiDefinition refused;
        refused.id = "refused";
        refused.name = "Refused";
        refused.url = "http://127.0.0.1:1/"; // nothing listens there
        refused.timeoutSeconds = 5;
        createWindow({missing, refused});

        call("missing", {});
        QMessageBox *box = nullptr;
        QTRY_VERIFY((box = m_window->findChild<QMessageBox *>("apiErrorBox")));
        QVERIFY(box->text().contains("404"));
        QVERIFY(box->informativeText().contains("path")); // the hint
        QVERIFY(box->detailedText().contains("no such thing")); // the start of the answer
        QCOMPARE(tabs()->count(), 0); // no document for an error
        box->close();
        QTRY_VERIFY(!m_window->findChild<QMessageBox *>("apiErrorBox"));

        call("refused", {});
        QTRY_VERIFY_WITH_TIMEOUT((box = m_window->findChild<QMessageBox *>("apiErrorBox")), 10000);
        QVERIFY(box->detailedText().contains("GET http://127.0.0.1:1/"));
        box->close();
    }

    // {{variables}} from the active environment, a secret one from the secret storage;
    // the environment in the menu and the status bar.
    void variablesAndEnvironments()
    {
        TestServer server;
        ApiEnvironments environments;
        environments.environments = {{"dev", "Dev", {{"base", server.base(), false}, {"token", {}, true}}},
                                     {"prod", "Prod", {{"base", "http://127.0.0.1:1", false}}}};
        environments.activeId = "dev";
        QVERIFY(environments.save(m_dir->filePath("api-environments.json")));
        ApiDefinition api;
        api.id = "me";
        api.name = "Me";
        api.url = "{{base}}/users/1";
        api.headers = {{"Authorization", "Bearer {{token}}"}};
        createWindow({api});
        auto *secrets = m_window->findChild<ApiSecrets *>();
        QVERIFY(secrets);
        QCOMPARE(secrets->kind(), ApiSecrets::Kind::Session);
        QVERIFY(secrets->current()->write("env/dev/token", "T0KEN"));

        auto *menu = m_window->findChild<QMenu *>("apiMenu");
        emit menu->aboutToShow();
        auto *envMenu = menu->findChild<QMenu *>("apiEnvironmentMenu");
        QVERIFY(envMenu);
        QVERIFY(envMenu->findChild<QAction *>("apiEnvironment:dev")->isChecked());
        QVERIFY(!envMenu->findChild<QAction *>("apiEnvironment:prod")->isChecked());
        QVERIFY(!envMenu->findChild<QAction *>("changeMasterPassword")->isEnabled()); // not the vault

        auto *label = m_window->findChild<QLabel *>("apiEnvironmentLabel");
        QVERIFY(label->isHidden()); // no API document yet
        call("me", {});
        QTRY_COMPARE(tabs()->count(), 1);
        bool sentToken = false;
        for (const QByteArray &line : server.lastHeaders)
            sentToken = sentToken || line.trimmed().compare("authorization: Bearer T0KEN", Qt::CaseInsensitive) == 0;
        QVERIFY2(sentToken, server.lastHeaders.join('|').constData());
        QVERIFY(label->isVisible());
        QVERIFY2(label->text().endsWith("Environment: Dev"), qPrintable(label->text())); // after status, time, size

        // No environment: the variables have no value, nothing is sent.
        menu->findChild<QAction *>("apiEnvironment:")->trigger();
        QVERIFY2(label->text().endsWith("No environment"), qPrintable(label->text()));
        // The choice is saved.
        QVERIFY(ApiEnvironments::load(m_dir->filePath("api-environments.json")).activeId.isEmpty());
        const int sent = int(server.requests.size());
        apiAction("me")->trigger();
        QMessageBox *box = nullptr;
        QTRY_VERIFY((box = m_window->findChild<QMessageBox *>("apiErrorBox")) && box->isVisible());
        QVERIFY(box->text().contains("base, token"));
        QVERIFY(!box->text().contains("T0KEN"));
        box->close();
        QTest::qWait(50);
        QCOMPARE(int(server.requests.size()), sent);
    }

    // A label with a shortcut ("C&ertificate:") needs a buddy; without one (e.g. a form row
    // whose field is a layout) Qt shows the "&" itself (bug 2026-11-12).
    void shortcutLabelsHaveBuddies()
    {
        const auto check = [](QWidget *root) {
            for (const QLabel *label : root->findChildren<QLabel *>()) {
                QString text = label->text();
                text.remove(QStringLiteral("&&"));
                if (label->textFormat() != Qt::RichText && text.contains(QLatin1Char('&')))
                    QVERIFY2(label->buddy(), qPrintable(root->objectName() + ": " + label->text()));
            }
        };
        ApiDefinition api = userApi("https://x");
        QVERIFY(ApiStore(m_dir->filePath("apis")).save({ApiNode::makeGroup("G", {ApiNode::request(api)})}));
        ApiStore store(m_dir->filePath("apis"));
        ApiManagerDialog manager(&store);
        check(&manager);
        ApiEnvironmentsDialog environments(ApiEnvironments{}, nullptr);
        check(&environments);
        AppSettings settings(std::make_unique<QSettings>(m_dir->filePath("p.ini"), QSettings::IniFormat));
        PreferencesDialog preferences(&settings);
        addDefaultPreferencesPages(preferences);
        check(&preferences);
    }

    void diagnosisHidesSecrets()
    {
        ApiRequest request;
        request.method = "GET";
        request.url = "https://example.org/x";
        request.headers = {{"Authorization", "Bearer very-secret"}, {"X-Api-Key", "k123"}, {"Accept", "application/json"}};
        ApiResponse response;
        response.status = 401;
        response.reason = "Unauthorized";
        const QString text = ApiClient::diagnosis(request, response);
        QVERIFY(!text.contains("very-secret"));
        QVERIFY(!text.contains("k123"));
        QVERIFY(text.contains("application/json"));
        QVERIFY(ApiClient::hint(request, response).contains("Authorization"));
    }

    void managingApis()
    {
        createWindow({});
        ApiStore *store = m_window->findChild<ApiActions *>()->store();
        ApiManagerDialog dialog(store);
        QTreeWidget *tree = dialog.tree();
        dialog.addGroup();
        dialog.findChild<QLineEdit *>("apiName")->setText("Shop");
        dialog.addRequest(); // inside the selected group
        dialog.findChild<QLineEdit *>("apiName")->setText("Status");
        dialog.findChild<QLineEdit *>("apiUrl")->setText("https://example.org/status");
        dialog.findChild<QComboBox *>("apiMethod")->setCurrentText("HEAD");
        dialog.findChild<QPushButton *>("addParameter")->click();
        dialog.findChild<QTableWidget *>("apiParameters")->item(0, 0)->setText("verbose");
        QCOMPARE(tree->topLevelItemCount(), 1);
        QCOMPARE(tree->topLevelItem(0)->childCount(), 1);
        dialog.duplicateItem(); // after the original, in the same group
        QCOMPARE(tree->topLevelItem(0)->childCount(), 2);
        dialog.removeItem();
        QCOMPARE(tree->topLevelItem(0)->childCount(), 1);
        tree->setCurrentItem(tree->topLevelItem(0)); // the group
        QVERIFY(dialog.exportFile(m_dir->filePath("export.json")));
        QVERIFY(dialog.importFile(m_dir->filePath("export.json"))); // as a new top-level entry
        QCOMPARE(tree->topLevelItemCount(), 2);
        QVERIFY(!(tree->topLevelItem(0)->child(0)->flags() & Qt::ItemIsDropEnabled)); // requests take no children
        QVERIFY(tree->topLevelItem(0)->flags() & Qt::ItemIsDropEnabled);
        dialog.accept();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QCOMPARE(store->roots().size(), size_t(2));
        QCOMPARE(store->roots().front().name(), QStringLiteral("Shop"));
        QCOMPARE(store->requests().front().method, QStringLiteral("HEAD"));
        QCOMPARE(store->requests().front().parameters.front().name, QStringLiteral("verbose"));
        QVERIFY(QFile::exists(m_dir->filePath("apis/shop.json")));
        QVERIFY(QFile::exists(m_dir->filePath("apis/shop-2.json")));
        // A broken API keeps the dialog open with the problems and selects it.
        ApiManagerDialog again(store);
        again.tree()->setCurrentItem(again.tree()->topLevelItem(0)->child(0));
        again.findChild<QLineEdit *>("apiUrl")->setText("not a url");
        again.tree()->setCurrentItem(again.tree()->topLevelItem(1));
        again.accept();
        QCOMPARE(again.result(), int(QDialog::Rejected));
        QVERIFY(!again.findChild<QLabel *>("apiProblems")->text().isEmpty());
        QCOMPARE(again.tree()->currentItem(), again.tree()->topLevelItem(0)->child(0));
    }

    void groupsBecomeSubmenus()
    {
        ApiDefinition one = userApi("https://example.org");
        one.id = "one";
        one.name = "Api 1";
        ApiDefinition two = one;
        two.id = "two";
        two.name = "Api 2";
        ApiDefinition five = one;
        five.id = "five";
        five.name = "api5";
        createWindow({}); // the window reads the API files when the menu opens
        QVERIFY(ApiStore(m_dir->filePath("apis")).save(
            {ApiNode::makeGroup("api-Gruppe1", {ApiNode::request(one), ApiNode::makeGroup("Untergruppe", {ApiNode::request(two)}, "sub")}, "g1"),
             ApiNode::makeGroup("Leer", {}, "empty"), ApiNode::request(five)}));
        auto *menu = m_window->findChild<QMenu *>("apiMenu");
        emit menu->aboutToShow();
        QMenu *group = menu->findChild<QMenu *>("apiGroup:g1");
        QVERIFY(group);
        QMenu *sub = group->findChild<QMenu *>("apiGroup:sub");
        QVERIFY(sub);
        QVERIFY(sub->findChild<QAction *>("api:two"));
        QVERIFY(menu->findChild<QAction *>("api:five"));
        QCOMPARE(menu->findChild<QAction *>("api:five")->parent(), menu); // a top-level request: no submenu
        QVERIFY(!menu->findChild<QMenu *>("apiGroup:empty")->actions().front()->isEnabled()); // "(empty)"
        // Opening the menu again does not pile up submenus.
        emit menu->aboutToShow();
        QCOMPARE(menu->findChildren<QMenu *>("apiGroup:g1").size(), 1);
    }

    // Pictures of the windows: WPLUS_SCREENSHOT=<file-%1.png>.
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("set WPLUS_SCREENSHOT=<file-%1.png>");
        TestServer server;
        ApiDefinition api = userApi(server.base());
        api.headers = {{"Accept", "application/json"}, {"Authorization", "Bearer {token}"}};
        ApiParameter token{"token"};
        token.description = "API token";
        ApiParameter verbose{"verbose", ApiParameter::Type::Boolean, false};
        api.parameters.push_back(token);
        api.parameters.push_back(verbose);
        api.parameters.front().pattern = "[0-9]{1,6}";
        ApiDefinition missing;
        missing.id = "missing";
        missing.name = "Missing";
        missing.url = server.base() + "/nothing";
        createWindow({api, missing});
        // A nested group as in the user's example.
        ApiDefinition orders = missing;
        orders.id = "orders";
        orders.name = "List orders";
        ApiDefinition order = missing;
        order.id = "order";
        order.name = "Get order";
        QVERIFY(ApiStore(m_dir->filePath("apis"))
                    .save({ApiNode::makeGroup("Shop", {ApiNode::request(api), ApiNode::makeGroup("Orders", {ApiNode::request(orders), ApiNode::request(order)})}),
                           ApiNode::request(missing)}));
        ApiManagerDialog manager(m_window->findChild<ApiActions *>()->store(), m_window.get());
        manager.show();
        QTest::qWait(100);
        QVERIFY(manager.grab().save(target.arg("manager")));
        manager.close();
        apiAction("users")->trigger();
        ApiParametersDialog *dialog = nullptr;
        QTRY_VERIFY((dialog = m_window->findChild<ApiParametersDialog *>()));
        qobject_cast<QLineEdit *>(dialog->field("id"))->setText("12a");
        QTest::qWait(100);
        QVERIFY(dialog->grab().save(target.arg("parameters")));
        dialog->reject();
        call("missing", {});
        QMessageBox *box = nullptr;
        QTRY_VERIFY((box = m_window->findChild<QMessageBox *>("apiErrorBox")));
        QTest::qWait(100);
        QVERIFY(box->grab().save(target.arg("error")));
        box->close();
    }
};

QTEST_MAIN(TestApi)
#include "tst_api.moc"
