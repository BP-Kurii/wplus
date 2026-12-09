// Import into the API menu: the YAML reader, OpenAPI 3 (YAML), Swagger 2,
// Postman collections and environments, and the import in Manage APIs (secret values go
// to the secret store, environments to the environments, everything passes the checks).

#include "app/ApiAuth.h"
#include "app/ApiAuthEditor.h"
#include "app/ApiDialogs.h"
#include "app/ApiImport.h"
#include "app/ApiProjectImport.h"
#include "app/ApiSecrets.h"
#include "core/YamlReader.h"

#include <QFile>
#include <QPushButton>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;

namespace {

QByteArray asset(const QString &name)
{
    QFile file(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/api/") + name);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QByteArray compact(const QJsonValue &value)
{
    return value.isObject() ? QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact)
                            : QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact);
}

const ApiNode *child(const ApiNode &node, const QString &name)
{
    for (const ApiNode &c : node.children)
        if (c.name() == name)
            return &c;
    return nullptr;
}

const ApiParameter *parameter(const ApiDefinition &d, const QString &name)
{
    for (const ApiParameter &p : d.parameters)
        if (p.name == name)
            return &p;
    return nullptr;
}

QString header(const ApiDefinition &d, const QString &name)
{
    for (const auto &[n, v] : d.headers)
        if (n == name)
            return v;
    return {};
}

} // namespace

// A request (or group) by name anywhere below the nodes, and the group it is in.
const ApiNode *findNode(const std::vector<ApiNode> &nodes, const QString &name, QString *group = nullptr, const QString &parent = {})
{
    for (const ApiNode &n : nodes) {
        if (n.name() == name) {
            if (group)
                *group = parent;
            return &n;
        }
        if (const ApiNode *inner = findNode(n.children, name, group, n.name()))
            return inner;
    }
    if (parent.isEmpty()) { // the outermost call: a placeholder instead of a crash
        static ApiNode missing;
        qWarning() << "missing node" << name;
        return &missing;
    }
    return nullptr;
}
const ApiParameter *findParameter(const ApiDefinition &d, const QString &name)
{
    for (const ApiParameter &p : d.parameters)
        if (p.name == name)
            return &p;
    static ApiParameter missing{QStringLiteral("<missing>")};
    qWarning() << "missing parameter" << name << "of" << d.name;
    return &missing;
}
QJsonObject bodyOf(const ApiDefinition &d)
{
    return QJsonDocument::fromJson(d.body.toUtf8()).object();
}
QString projectFolder(const char *name)
{
    return QStringLiteral(WPLUS_TEST_ASSETS_DIR "/api/projects/") + QLatin1String(name);
}

class TestApiImport : public QObject
{
    Q_OBJECT

private slots:
    // ---------------------------------------------------------------- projects

    void symfonyAttributes()
    {
        const ApiImportResult r = Api::importProject(projectFolder("symfony-attributes"));
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        QCOMPARE(r.kind, QStringLiteral("Symfony"));
        QCOMPARE(r.nodes.size(), size_t(1));
        QCOMPARE(r.nodes[0].name(), QStringLiteral("symfony-attributes (Symfony)"));
        QCOMPARE(r.nodes[0].variables.front().value, QStringLiteral("https://shop.example.test")); // DEFAULT_URI in .env
        QString group;
        // Mapped query parameters with types and defaults.
        const ApiNode *list = findNode(r.nodes, "order_list", &group);
        QVERIFY(list);
        QCOMPARE(group, QStringLiteral("Order"));
        QCOMPARE(list->api.method, QStringLiteral("GET"));
        QCOMPARE(list->api.url, QStringLiteral("{{baseUrl}}/api/orders"));
        QCOMPARE(findParameter(list->api, "page")->type, ApiParameter::Type::Integer);
        QCOMPARE(findParameter(list->api, "page")->defaultValue, QStringLiteral("1"));
        QVERIFY(!findParameter(list->api, "page")->required);
        QVERIFY(!findParameter(list->api, "status")->required);
        // Path parameter with its requirement, a query read and a header read.
        const ApiNode *show = findNode(r.nodes, "order_show");
        QCOMPARE(show->api.url, QStringLiteral("{{baseUrl}}/api/orders/{id}"));
        QCOMPARE(findParameter(show->api, "id")->type, ApiParameter::Type::Integer);
        QCOMPARE(findParameter(show->api, "id")->pattern, QStringLiteral("\\d+"));
        QCOMPARE(findParameter(show->api, "lang")->defaultValue, QStringLiteral("de"));
        QVERIFY(findParameter(show->api, "XApiKey"));
        QCOMPARE(show->api.headers.front(), (std::pair<QString, QString>{"X-Api-Key", "{XApiKey}"}));
        // A JSON body from the payload class: nested classes, enum, list, adder, serialized name.
        const ApiNode *create = findNode(r.nodes, "order_create");
        QCOMPARE(create->api.method, QStringLiteral("POST"));
        const QJsonObject body = bodyOf(create->api);
        QCOMPARE(body.value("customer").toString(), QString());
        QVERIFY(body.value("delivery_date").toString().startsWith("2025-"));
        QCOMPARE(body.value("express").toBool(true), false);
        QCOMPARE(body.value("address").toObject().value("zip").toInt(-1), 0);
        QCOMPARE(body.value("address").toObject().value("country").toString(), QStringLiteral("DE"));
        QCOMPARE(body.value("items").toArray().first().toObject().keys(), (QStringList{"price", "quantity", "sku"}));
        QVERIFY(body.value("tags").isArray());
        // Keys read from the decoded body.
        const ApiNode *note = findNode(r.nodes, "order_note");
        QCOMPARE(note->api.method, QStringLiteral("PUT"));
        QCOMPARE(bodyOf(note->api).value("note").toObject().keys(), (QStringList{"text"}));
        QVERIFY(bodyOf(note->api).contains("author"));
        // Files and form fields: multipart.
        const ApiNode *attach = findNode(r.nodes, "order_attach");
        QCOMPARE(attach->api.bodyKind, ApiDefinition::BodyKind::Multipart);
        QCOMPARE(attach->api.formFields.size(), size_t(2));
        // A page that renders a template; a route from config/routes.yaml.
        findNode(r.nodes, "order_overview", &group);
        QCOMPARE(group, QStringLiteral("HTML pages"));
        const ApiNode *health = findNode(r.nodes, "health", &group);
        QVERIFY(health);
        QCOMPARE(group, QStringLiteral("Health"));
    }

    void symfonyNelmioAndRoutesPhp()
    {
        const ApiImportResult r = Api::importProject(projectFolder("symfony-nelmio"));
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        QString group;
        // OpenAPI attributes: the summary names it, the tag groups it, parameters with descriptions.
        const ApiNode *search = findNode(r.nodes, "Search users", &group);
        QVERIFY(search);
        QCOMPARE(group, QStringLiteral("Users"));
        QCOMPARE(search->api.url, QStringLiteral("{{baseUrl}}/api/users/search"));
        QVERIFY(findParameter(search->api, "q")->required);
        QCOMPARE(findParameter(search->api, "q")->description, QStringLiteral("Search text"));
        QCOMPARE(findParameter(search->api, "limit")->type, ApiParameter::Type::Integer);
        // [Class::class, 'method'], the request from the RequestStack handed to a service that
        // deserializes it into a class whose list type comes from the validator metadata.
        const ApiNode *import = findNode(r.nodes, "user_import", &group);
        QVERIFY(import);
        QCOMPARE(import->api.method, QStringLiteral("POST"));
        const QJsonObject body = bodyOf(import->api);
        QVERIFY(body.contains("source"));
        QCOMPARE(body.value("users").toArray().first().toObject().keys(), (QStringList{"age", "email", "name"}));
        QVERIFY(r.warnings.join('\n').contains("baseUrl")); // no URL in .env
    }

    void flask()
    {
        QCOMPARE(Api::projectFramework(projectFolder("flask-app")), QStringLiteral("Flask"));
        const ApiImportResult r = Api::importProject(projectFolder("flask-app"));
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        QCOMPARE(r.nodes[0].variables.front().value, QStringLiteral("http://localhost:5000"));
        QString group;
        // Blueprint prefix and the prefix it is registered with; typed query values.
        const ApiNode *list = findNode(r.nodes, "list_users", &group);
        QVERIFY(list);
        QCOMPARE(group, QStringLiteral("bp"));
        QCOMPARE(list->api.url, QStringLiteral("{{baseUrl}}/api/users/"));
        QCOMPARE(findParameter(list->api, "page")->type, ApiParameter::Type::Integer);
        QCOMPARE(findParameter(list->api, "page")->defaultValue, QStringLiteral("1"));
        QVERIFY(!findParameter(list->api, "q")->required);
        // <int:id>, several methods: the one that sends the JSON body.
        const ApiNode *user = findNode(r.nodes, "user (GET/PUT)");
        QVERIFY(user);
        QCOMPARE(user->api.method, QStringLiteral("PUT"));
        QCOMPARE(user->api.url, QStringLiteral("{{baseUrl}}/api/users/{user_id}"));
        QCOMPARE(findParameter(user->api, "user_id")->type, ApiParameter::Type::Integer);
        QCOMPARE(bodyOf(user->api).value("address").toObject().keys(), (QStringList{"city"}));
        // Files, form fields, headers.
        const ApiNode *avatar = findNode(r.nodes, "avatar");
        QCOMPARE(avatar->api.bodyKind, ApiDefinition::BodyKind::Multipart);
        QVERIFY(!findParameter(avatar->api, "user_id")->pattern.isEmpty()); // uuid
        QVERIFY(findParameter(avatar->api, "XToken"));
        findNode(r.nodes, "index", &group);
        QCOMPARE(group, QStringLiteral("HTML pages"));
        QVERIFY(findNode(r.nodes, "health"));
    }

    void fastApi()
    {
        QCOMPARE(Api::projectFramework(projectFolder("fastapi-app")), QStringLiteral("FastAPI"));
        const ApiImportResult r = Api::importProject(projectFolder("fastapi-app"));
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        const ApiNode *read = findNode(r.nodes, "read_item");
        QVERIFY(read);
        QCOMPARE(read->api.url, QStringLiteral("{{baseUrl}}/items/{item_id}"));
        QCOMPARE(findParameter(read->api, "item_id")->type, ApiParameter::Type::Integer);
        QVERIFY(!findParameter(read->api, "q")->required);
        QCOMPARE(findParameter(read->api, "limit")->defaultValue, QStringLiteral("10"));
        // A Pydantic body with a nested list, a header parameter.
        const ApiNode *create = findNode(r.nodes, "create_item");
        QCOMPARE(create->api.method, QStringLiteral("POST"));
        const QJsonObject body = bodyOf(create->api);
        QCOMPARE(body.keys(), (QStringList{"available", "price", "tags", "title"}));
        QCOMPARE(body.value("tags").toArray().first().toObject().keys(), (QStringList{"name"}));
        QCOMPARE(create->api.headers.front().first, QStringLiteral("x-token"));
        // A router with its own prefix, included with another.
        const ApiNode *remove = findNode(r.nodes, "remove");
        QCOMPARE(remove->api.method, QStringLiteral("DELETE"));
        QCOMPARE(remove->api.url, QStringLiteral("{{baseUrl}}/v1/stock/{sku}"));
    }

    void projectInTheManager()
    {
        QTemporaryDir dir;
        ApiSecrets secrets(dir.filePath("v.vault"));
        secrets.setKind(ApiSecrets::Kind::Session);
        ApiStore store(dir.filePath("apis"));
        ApiManagerDialog dialog(&store, nullptr, &secrets);
        QVERIFY(dialog.findChild<QPushButton *>("importProject"));
        QString error;
        QVERIFY2(dialog.importProject(projectFolder("flask-app"), &error), qPrintable(error));
        {
            std::function<void(const ApiNode &)> check = [&](const ApiNode &n) {
                if (!n.group)
                    QVERIFY2(Api::validate(n.api).isEmpty(), qPrintable(n.name() + ": " + Api::validate(n.api).join("; ")));
                for (const ApiNode &c : n.children)
                    check(c);
            };
            for (const char *project : {"flask-app", "fastapi-app", "symfony-attributes", "symfony-nelmio"})
                for (const ApiNode &n : Api::importProject(projectFolder(project)).nodes)
                    check(n);
        }
        QVERIFY2(dialog.importSummary().startsWith("Flask: 5 request"), qPrintable(dialog.importSummary()));
        QCOMPARE(dialog.tree()->topLevelItemCount(), 1);
        QVERIFY(!dialog.importProject(dir.path(), &error)); // no project
        QVERIFY(!error.isEmpty());
        dialog.accept();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
    }

    void projectWithOpenApiFile()
    {
        // An OpenAPI description in the project is taken as it is.
        QTemporaryDir dir;
        QDir().mkpath(dir.filePath("docs"));
        QFile::copy(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/api/petstore-openapi3.yaml"), dir.filePath("docs/openapi.yaml"));
        QFile composer(dir.filePath("composer.json"));
        QVERIFY(composer.open(QIODevice::WriteOnly));
        composer.write(R"({"require": {"symfony/framework-bundle": "7.1.*"}})");
        composer.close();
        const ApiImportResult r = Api::importProject(dir.path());
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        QVERIFY2(r.kind.contains("docs/openapi.yaml"), qPrintable(r.kind));
        QVERIFY(r.requestCount() > 0);
        // Not a project at all.
        QTemporaryDir empty;
        QVERIFY(!Api::importProject(empty.path()).error.isEmpty());
    }

    void yaml()
    {
        QString error;
        const QJsonValue v = readYaml(R"(# a comment
---
name: w+   # trailing comment
count: 3
ratio: 1.5
on: true
nothing: ~
empty:
quoted: "a: b # not a comment"
single: 'it''s'
escapes: "tab\tline\nend ä"
list:
  - one
  - two: 2
    three: 3
  - - nested
inline: [1, "two", {a: b}]
map: {x: 1, y: [true, null]}
folded: >
  first
  second

  third
literal: |-
  keep
    indented
base: &base
  host: example.org
  port: 80
derived:
  <<: *base
  port: 8080
alias: *base
sameIndentList:
- a
- b
multiline plain: this goes
  on here
)",
                                      &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        const QJsonObject o = v.toObject();
        QCOMPARE(o.value("name").toString(), QStringLiteral("w+"));
        QCOMPARE(o.value("count").toDouble(), 3.0);
        QCOMPARE(o.value("ratio").toDouble(), 1.5);
        QCOMPARE(o.value("on").toBool(), true);
        QVERIFY(o.value("nothing").isNull());
        QVERIFY(o.value("empty").isNull());
        QCOMPARE(o.value("quoted").toString(), QStringLiteral("a: b # not a comment"));
        QCOMPARE(o.value("single").toString(), QStringLiteral("it's"));
        QCOMPARE(o.value("escapes").toString(), QStringLiteral("tab\tline\nend ä"));
        QCOMPARE(compact(o.value("list")), QByteArray(R"(["one",{"three":3,"two":2},["nested"]])"));
        QCOMPARE(compact(o.value("inline")), QByteArray(R"([1,"two",{"a":"b"}])"));
        QCOMPARE(compact(o.value("map")), QByteArray(R"({"x":1,"y":[true,null]})"));
        QCOMPARE(o.value("folded").toString(), QStringLiteral("first second\nthird\n"));
        QCOMPARE(o.value("literal").toString(), QStringLiteral("keep\n  indented"));
        QCOMPARE(compact(o.value("derived")), QByteArray(R"({"host":"example.org","port":8080})"));
        QCOMPARE(compact(o.value("alias")), QByteArray(R"({"host":"example.org","port":80})"));
        QCOMPARE(compact(o.value("sameIndentList")), QByteArray(R"(["a","b"])"));
        QCOMPARE(o.value("multiline plain").toString(), QStringLiteral("this goes on here"));

        QCOMPARE(compact(readYaml("- a\n- b: [1,\n    2]\n")), QByteArray(R"(["a",{"b":[1,2]}])"));
        QVERIFY(readYaml("a: 1\n---\nb: 2\n").toObject().contains("a")); // the first document only
        readYaml("a: \"open\n", &error);
        QVERIFY(!error.isEmpty());
        error.clear();
        readYaml("a: *nothing\n", &error);
        QVERIFY(error.contains("nothing"));
    }

    void openApi3()
    {
        const ApiImportResult r = Api::importData(asset("petstore-openapi3.yaml"));
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        QCOMPARE(r.kind, QStringLiteral("OpenAPI 3.0.3"));
        QCOMPARE(r.nodes.size(), size_t(1));
        const ApiNode &root = r.nodes.front();
        QCOMPARE(root.name(), QStringLiteral("Swagger Petstore"));
        // Two servers: environments with {{baseUrl}}; the server variable is filled in.
        QCOMPARE(r.environments.size(), size_t(2));
        QCOMPARE(r.environments[0].name, QStringLiteral("Swagger Petstore: Production"));
        QCOMPARE(r.environments[0].variables.front().value, QStringLiteral("https://petstore3.swagger.io/api/v3"));
        QCOMPARE(r.environments[1].variables.front().value, QStringLiteral("https://staging.example.org/api/v3"));
        QCOMPARE(root.api.auth.kind, ApiAuth::Kind::ApiKey);
        QCOMPARE(root.api.auth.keyName, QStringLiteral("api_key"));
        // Tags become groups in their order; untagged operations follow.
        QCOMPARE(root.children.size(), size_t(3));
        QCOMPARE(root.children[0].name(), QStringLiteral("pet"));
        QCOMPARE(root.children[1].name(), QStringLiteral("store"));
        QCOMPARE(root.children[2].name(), QStringLiteral("Health check"));
        QCOMPARE(r.requestCount(), 8);
        const ApiNode &pet = root.children[0];

        const ApiDefinition &add = child(pet, "Add a new pet to the store")->api;
        QCOMPARE(add.method, QStringLiteral("POST"));
        QCOMPARE(add.url, QStringLiteral("{{baseUrl}}/pet"));
        QCOMPARE(add.contentType, QStringLiteral("application/json"));
        const QJsonObject body = QJsonDocument::fromJson(add.body.toUtf8()).object();
        QCOMPARE(body.value("name").toString(), QStringLiteral("doggie"));
        QVERIFY(!body.contains("id")); // read-only
        QCOMPARE(compact(body.value("category")), QByteArray(R"({"id":1,"name":"Dogs"})"));
        QCOMPARE(add.auth.kind, ApiAuth::Kind::Inherit);

        const ApiDefinition &find = child(pet, "Finds Pets by status")->api;
        const ApiParameter *status = parameter(find, "status");
        QVERIFY(status && !status->required);
        QCOMPARE(status->defaultValue, QStringLiteral("available"));
        QVERIFY(status->description.contains("sold"));

        const ApiDefinition &get = child(pet, "Find pet by ID")->api;
        QCOMPARE(get.url, QStringLiteral("{{baseUrl}}/pet/{petId}"));
        QVERIFY(parameter(get, "petId") && parameter(get, "petId")->type == ApiParameter::Type::Integer && parameter(get, "petId")->required);
        QCOMPARE(header(get, "X-Trace"), QStringLiteral("{X-Trace}"));
        QCOMPARE(parameter(get, "X-Trace")->pattern, QStringLiteral("^[a-z]+$"));

        QCOMPARE(child(pet, "deletePet")->api.auth.kind, ApiAuth::Kind::None); // security: []

        const ApiDefinition &upload = child(pet, "uploads an image")->api;
        QCOMPARE(upload.bodyKind, ApiDefinition::BodyKind::Multipart);
        QCOMPARE(upload.formFields.size(), size_t(2));
        QVERIFY(upload.formFields[1].file);
        QCOMPARE(upload.formFields[1].value, QStringLiteral("{file}"));
        QVERIFY(parameter(upload, "file"));
        QCOMPARE(upload.auth.kind, ApiAuth::Kind::OAuth2);
        QCOMPARE(upload.auth.grant, ApiAuth::Grant::ClientCredentials);
        QCOMPARE(upload.auth.tokenUrl, QStringLiteral("https://petstore3.swagger.io/oauth/token"));
        QCOMPARE(upload.auth.scope, QStringLiteral("write:pets read:pets"));
        QCOMPARE(upload.auth.clientId, QStringLiteral("{{clientId}}"));

        const ApiDefinition &order = child(root.children[1], "Place an order for a pet")->api;
        QCOMPARE(QJsonDocument::fromJson(order.body.toUtf8()).object().value("quantity").toInt(), 7);
        QVERIFY(r.warnings.join('\n').contains("OPTIONS /ping"));
        // Every request passes the checks of Manage APIs.
        std::function<void(const ApiNode &)> check = [&](const ApiNode &node) {
            if (!node.group)
                QVERIFY2((Api::validate(node.api) + Api::validateAuth(node.api.auth)).isEmpty(), qPrintable(node.name()));
            for (const ApiNode &c : node.children)
                check(c);
        };
        check(root);
    }

    void swagger2()
    {
        const ApiImportResult r = Api::importData(asset("petstore-swagger2.json"));
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        QCOMPARE(r.kind, QStringLiteral("Swagger 2.0"));
        QCOMPARE(r.environments.size(), size_t(2));
        QCOMPARE(r.environments[0].variables.front().value, QStringLiteral("https://petstore.swagger.io/v2"));
        QCOMPARE(r.environments[1].variables.front().value, QStringLiteral("http://petstore.swagger.io/v2"));
        const ApiNode &root = r.nodes.front();
        const ApiDefinition &add = child(*child(root, "pet"), "Add a new pet")->api;
        QCOMPARE(compact(QJsonDocument::fromJson(add.body.toUtf8()).object()), QByteArray(R"({"name":"doggie","tags":["string"]})"));
        QCOMPARE(add.auth.kind, ApiAuth::Kind::OAuth2);
        QCOMPARE(add.auth.grant, ApiAuth::Grant::AuthorizationCode);
        QCOMPARE(add.auth.authorizationUrl, QStringLiteral("https://petstore.swagger.io/oauth/authorize"));
        const ApiDefinition &upload = child(*child(root, "pet"), "uploads an image")->api;
        QCOMPARE(upload.bodyKind, ApiDefinition::BodyKind::Multipart);
        QVERIFY(upload.formFields[1].file);
        const ApiDefinition &login = child(*child(root, "user"), "Logs user into the system")->api;
        QCOMPARE(login.auth.kind, ApiAuth::Kind::Basic);
        QCOMPARE(login.parameters.size(), size_t(2));
    }

    void postman()
    {
        const ApiImportResult r = Api::importData(asset("postman-collection.json"));
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        QCOMPARE(r.kind, QStringLiteral("Postman"));
        const ApiNode &root = r.nodes.front();
        QCOMPARE(root.name(), QStringLiteral("Shop API"));
        QCOMPARE(root.api.auth.kind, ApiAuth::Kind::Bearer);
        QCOMPARE(r.authSecrets.value(root.id()).value("token"), QStringLiteral("{{token}}"));
        QCOMPARE(root.variables, (std::vector<ApiVariable>{{"baseUrl", "https://shop.example.org/api", false, {}}}));
        QCOMPARE(r.requestCount(), 6);

        const ApiDefinition &login = child(*child(root, "Auth"), "Login")->api;
        QCOMPARE(login.auth.kind, ApiAuth::Kind::None);
        QCOMPARE(login.bodyKind, ApiDefinition::BodyKind::Form);
        QCOMPARE(login.formFields.size(), size_t(2)); // the disabled field is left out
        QCOMPARE(login.formFields[1].value, QStringLiteral("{{password}}"));
        QVERIFY(r.warnings.join('\n').contains("Login: scripts (test)"));

        const ApiNode &orders = *child(root, "Orders");
        QCOMPARE(orders.api.auth.kind, ApiAuth::Kind::ApiKey);
        QCOMPARE(orders.api.auth.keyName, QStringLiteral("X-Api-Key"));
        QCOMPARE(r.authSecrets.value(orders.id()).value("keyValue"), QStringLiteral("s3cr3t-key"));
        const ApiDefinition &get = child(orders, "Get order")->api;
        QCOMPARE(get.url, QStringLiteral("{{baseUrl}}/orders/{orderId}?expand=items"));
        QCOMPARE(parameter(get, "orderId")->defaultValue, QStringLiteral("42"));
        QCOMPARE(get.headers.size(), size_t(1)); // the disabled header is left out
        QCOMPARE(get.auth.kind, ApiAuth::Kind::Inherit);
        const ApiDefinition &create = child(orders, "Create order")->api;
        QCOMPARE(create.contentType, QStringLiteral("application/json"));
        QVERIFY(create.body.contains("\"book\""));
        const ApiDefinition &invoice = child(orders, "Upload invoice")->api;
        QCOMPARE(invoice.bodyKind, ApiDefinition::BodyKind::Multipart);
        QCOMPARE(invoice.formFields[1].value, QStringLiteral("{invoice}"));

        const ApiDefinition &graphql = child(root, "GraphQL search")->api;
        QCOMPARE(graphql.url, QStringLiteral("https://shop.example.org/graphql"));
        const QJsonObject query = QJsonDocument::fromJson(graphql.body.toUtf8()).object();
        QCOMPARE(query.value("variables").toObject().value("first").toInt(), 5);
        QCOMPARE(graphql.auth.kind, ApiAuth::Kind::OAuth2);
        QCOMPARE(graphql.auth.clientId, QStringLiteral("shop-client"));
        QVERIFY(graphql.auth.clientSecretInBody);
        QCOMPARE(r.authSecrets.value(graphql.id).value("clientSecret"), QStringLiteral("client-s3cret"));
        QVERIFY(r.warnings.join('\n').contains("digest"));

        const ApiImportResult env = Api::importData(asset("postman-environment.json"));
        QCOMPARE(env.kind, QStringLiteral("Postman environment"));
        QCOMPARE(env.environments.size(), size_t(1));
        const ApiEnvironment &e = env.environments.front();
        QCOMPARE(e.name, QStringLiteral("Shop staging"));
        QCOMPARE(e.variables.size(), size_t(2));
        QVERIFY(e.variables[1].secret && e.variables[1].value.isEmpty());
        QCOMPARE(env.environmentSecrets.value(Api::environmentSecretPrefix(e.id) + "password"), QStringLiteral("env-pa55word"));

        QVERIFY(!Api::importData(R"({"something": "else"})").error.isEmpty());
        QVERIFY(!Api::isForeignApiFile(R"({"format": "wplus-api", "version": 2})"));
    }

    void managerImport()
    {
        QTemporaryDir dir;
        ApiSecrets secrets(dir.filePath("v.vault"));
        secrets.setKind(ApiSecrets::Kind::Session);
        ApiStore store(dir.filePath("apis"));
        std::vector<ApiEnvironment> imported;
        ApiManagerDialog dialog(&store, nullptr, &secrets);
        dialog.setEnvironmentImporter([&](const std::vector<ApiEnvironment> &added, const QHash<QString, QString> &values, QString *) {
            imported.insert(imported.end(), added.begin(), added.end());
            for (auto it = values.cbegin(); it != values.cend(); ++it)
                secrets.current()->write(it.key(), it.value());
            return true;
        });
        QString error;
        QVERIFY2(dialog.importFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/api/postman-collection.json"), &error), qPrintable(error));
        QVERIFY2(dialog.importSummary().startsWith("Postman: 6 request"), qPrintable(dialog.importSummary()));
        QVERIFY(dialog.importSummary().contains("scripts"));
        QVERIFY(dialog.importFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/api/petstore-openapi3.yaml"), &error));
        QCOMPARE(imported.size(), size_t(2)); // the servers
        QVERIFY(dialog.importFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/api/postman-environment.json"), &error));
        QCOMPARE(imported.size(), size_t(3));
        QCOMPARE(dialog.tree()->topLevelItemCount(), 2);
        dialog.accept(); // everything passes the checks; the secrets are stored
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        ApiStore saved(dir.filePath("apis"));
        QCOMPARE(saved.roots().size(), size_t(2));
        const ApiNode &shop = saved.roots().front();
        QCOMPARE(secrets.current()->read(Api::authSecretKey(shop.id(), "token")).value_or(QString()), QStringLiteral("{{token}}"));
        QFile file(saved.folder() + "/shop-api.json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray json = file.readAll();
        QVERIFY(!json.contains("s3cr3t-key"));
        QVERIFY(!json.contains("client-s3cret"));
        QCOMPARE(secrets.current()->read(Api::environmentSecretPrefix(imported[2].id) + "password").value_or(QString()),
                 QStringLiteral("env-pa55word"));
    }
};

QTEST_MAIN(TestApiImport)
#include "tst_apiimport.moc"
