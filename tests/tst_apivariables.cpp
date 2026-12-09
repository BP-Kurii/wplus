// {{variables}} of the API menu: resolution order, secrets from the
// store and masked, environments file without secret values, group variables in the API
// files, the variable editor's secret changes, the environments dialog and the secret
// storage kinds (vault with master password prompts, moving between kinds).

#include "app/ApiClient.h"
#include "app/ApiDialogs.h"
#include "app/ApiEnvironmentDialogs.h"
#include "app/ApiSecrets.h"
#include "app/ApiVariables.h"

#include <QDialogButtonBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;

namespace {

ApiVariable var(const QString &name, const QString &value, bool secret = false)
{
    return {name, value, secret};
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

VaultSecretStore::Parameters fast()
{
    VaultSecretStore::Parameters p;
    p.blocks = 64;
    p.passes = 1;
    return p;
}

} // namespace

class TestApiVariables : public QObject
{
    Q_OBJECT

private slots:
    void names()
    {
        QCOMPARE(Api::variableNames(QStringLiteral("{{base}}/users/{id}?k={{ key }}&b={{base}}")),
                 (QStringList{"base", "key"}));
        QVERIFY(Api::variableNames(QStringLiteral("{single} {{ }} {{9x}}")).isEmpty());
        ApiDefinition d;
        d.method = QStringLiteral("POST");
        d.url = QStringLiteral("{{base}}/x");
        d.headers = {{QStringLiteral("{{headerName}}"), QStringLiteral("Bearer {{token}}")}};
        d.body = QStringLiteral("{\"a\": \"{{value}}\"}");
        QCOMPARE(Api::variableNames(d), (QStringList{"base", "headerName", "token", "value"}));
        d.method = QStringLiteral("GET"); // no body: its variables do not count
        QCOMPARE(Api::variableNames(d), (QStringList{"base", "headerName", "token"}));
    }

    void resolutionOrder()
    {
        ApiEnvironments environments;
        environments.globals = {var("base", "https://global"), var("onlyGlobal", "g")};
        environments.environments = {{"dev", "Dev", {var("base", "https://dev"), var("onlyEnv", "e")}},
                                     {"prod", "Prod", {var("base", "https://prod")}}};
        ApiNode outer = ApiNode::makeGroup("Outer", {}, "outer");
        outer.variables = {var("base", "https://outer"), var("onlyOuter", "o")};
        ApiNode inner = ApiNode::makeGroup("Inner", {}, "inner");
        inner.variables = {var("onlyInner", "i")};

        ApiDefinition d;
        d.url = QStringLiteral("{{base}}/{{onlyGlobal}}/{{onlyEnv}}/{{onlyOuter}}/{{onlyInner}}");
        // Without an environment: groups, then the global ones.
        auto layers = Api::layersFor({&inner, &outer}, environments);
        Api::Resolved r = Api::resolve(d, layers, nullptr);
        QCOMPARE(r.missing, QStringList{"onlyEnv"});
        QCOMPARE(r.definition.url, QStringLiteral("https://outer/g/{{onlyEnv}}/o/i")); // a missing one stays
        // With Dev: the group still wins over the environment.
        environments.activeId = "dev";
        layers = Api::layersFor({&inner, &outer}, environments);
        r = Api::resolve(d, layers, nullptr);
        QVERIFY(r.missing.isEmpty());
        QCOMPARE(r.definition.url, QStringLiteral("https://outer/g/e/o/i"));
        // Outside the groups: the environment wins over the global one.
        d.url = QStringLiteral("{{base}}/{{onlyGlobal}}");
        QCOMPARE(Api::resolve(d, Api::layersFor({}, environments), nullptr).definition.url, QStringLiteral("https://dev/g"));
        environments.activeId = "prod";
        QCOMPARE(Api::resolve(d, Api::layersFor({}, environments), nullptr).definition.url, QStringLiteral("https://prod/g"));
    }

    void valuesAreInsertedAsTheyAre()
    {
        ApiEnvironments environments;
        environments.globals = {var("q", "a b&c"), var("json", "say \"hi\"")};
        ApiDefinition d;
        d.method = QStringLiteral("POST");
        d.url = QStringLiteral("http://h/{{q}}");
        d.body = QStringLiteral("{\"t\": \"{{json}}\", \"id\": {id}}");
        ApiParameter id;
        id.name = QStringLiteral("id");
        d.parameters.push_back(id);
        const Api::Resolved r = Api::resolve(d, Api::layersFor({}, environments), nullptr);
        QCOMPARE(r.definition.url, QStringLiteral("http://h/a b&c"));
        QCOMPARE(r.definition.body, QStringLiteral("{\"t\": \"say \"hi\"\", \"id\": {id}}"));
        // The {parameters} are filled in afterwards as before.
        const ApiRequest request = Api::build(r.definition, {{"id", "7"}});
        QCOMPARE(request.body, QByteArray("{\"t\": \"say \"hi\"\", \"id\": 7}"));
    }

    void secretsComeFromTheStoreAndAreMasked()
    {
        ApiEnvironments environments;
        environments.environments = {{"dev", "Dev", {var("token", {}, true)}}};
        environments.activeId = "dev";
        ApiNode group = ApiNode::makeGroup("G", {}, "g1");
        group.variables = {var("key", {}, true)};
        ApiDefinition d;
        d.url = QStringLiteral("http://h/x?key={{key}}");
        d.headers = {{QStringLiteral("Authorization"), QStringLiteral("Bearer {{token}}")}};
        const auto layers = Api::layersFor({&group}, environments);
        QVERIFY(Api::usesSecrets(d, layers));

        MemorySecretStore store;
        QVERIFY(store.write("env/dev/token", "T0KEN"));
        QVERIFY(store.write("group/g1/key", "K3Y"));
        // Without the store: missing.
        QCOMPARE(Api::resolve(d, layers, nullptr).missing, (QStringList{"key", "token"}));
        const Api::Resolved r = Api::resolve(d, layers, &store);
        QVERIFY(r.missing.isEmpty());
        QCOMPARE(r.definition.url, QStringLiteral("http://h/x?key=K3Y"));
        QCOMPARE(r.definition.headers.front().second, QStringLiteral("Bearer T0KEN"));
        QCOMPARE(r.secretValues, (QStringList{"K3Y", "T0KEN"}));

        // The diagnosis never shows them, also not in an echoing answer or a header named harmlessly.
        ApiRequest request = Api::build(r.definition, {});
        request.headers.emplace_back("X-Harmless", "T0KEN");
        request.secrets = r.secretValues;
        ApiResponse response;
        response.status = 401;
        response.reason = "Unauthorized";
        response.body = "bad token T0KEN";
        const QString text = ApiClient::diagnosis(request, response);
        QVERIFY(!text.contains("T0KEN"));
        QVERIFY(!text.contains("K3Y"));
        QVERIFY(text.contains("key=***"));
        QCOMPARE(ApiClient::masked("a K3Y b", r.secretValues), QStringLiteral("a *** b"));
    }

    void environmentsFile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("api-environments.json");
        QString error;
        QVERIFY(ApiEnvironments::load(path, &error).environments.empty()); // missing: empty, fine
        QVERIFY(error.isEmpty());
        ApiEnvironments environments;
        environments.globals = {var("base", "https://x"), var("apiKey", "s3cret", true)};
        environments.environments = {{"dev", "Dev", {var("token", "t0p", true), var("user", "anna")}}};
        environments.activeId = "dev";
        QVERIFY(environments.save(path, &error));
        const QByteArray data = readFile(path);
        QVERIFY(!data.contains("s3cret"));
        QVERIFY(!data.contains("t0p"));
        QVERIFY(data.contains("\"apiKey\""));
        const ApiEnvironments back = ApiEnvironments::load(path, &error);
        ApiEnvironments expected = environments;
        expected.globals[1].value.clear();
        expected.environments[0].variables[0].value.clear();
        QCOMPARE(back, expected);
        QCOMPARE(back.active()->name, QStringLiteral("Dev"));
        // An unknown active id is no environment; broken files report an error.
        QVERIFY(ApiEnvironments::fromJson(R"({"active": "gone"})").activeId.isEmpty());
        ApiEnvironments::fromJson("{broken", &error);
        QVERIFY(!error.isEmpty());
    }

    void groupVariablesInApiFiles()
    {
        QTemporaryDir dir;
        ApiDefinition request;
        request.id = "r1";
        request.name = "Users";
        request.url = "{{base}}/users";
        ApiNode inner = ApiNode::makeGroup("Inner", {ApiNode::request(request)}, "inner");
        inner.variables = {var("base", "https://inner")};
        ApiNode outer = ApiNode::makeGroup("Outer", {inner}, "outer");
        outer.variables = {var("token", "secret-value", true), var("plain", "p")};
        ApiStore store(dir.filePath("apis"));
        QVERIFY(store.save({outer}));
        QVERIFY(!readFile(dir.filePath("apis/outer.json")).contains("secret-value"));
        ApiStore again(dir.filePath("apis"));
        const std::vector<const ApiNode *> groups = again.groupsOf("r1");
        QCOMPARE(groups.size(), size_t(2));
        QCOMPARE(groups[0]->id(), QStringLiteral("inner")); // nearest first
        QCOMPARE(groups[1]->variables, (std::vector<ApiVariable>{var("token", {}, true), var("plain", "p")}));
        QVERIFY(again.groupsOf("nothing").empty());
        // The export leaves the secret value out as well.
        QVERIFY(ApiStore::exportTo(dir.filePath("export.json"), outer));
        QVERIFY(!readFile(dir.filePath("export.json")).contains("secret-value"));
    }

    void validation()
    {
        QVERIFY(Api::validateVariables({var("a", "1"), var("b.c-d_e", "2")}).isEmpty());
        QCOMPARE(Api::validateVariables({var("a", "1"), var("a", "2")}).size(), 1);
        QCOMPARE(Api::validateVariables({var("9x", "1")}).size(), 1);
        QCOMPARE(Api::validateVariables({var("", "1")}).size(), 1);
    }

    void editorSecretChanges()
    {
        ApiVariablesEditor editor;
        editor.setVariables({var("token", {}, true), var("key", {}, true), var("old", {}, true), var("user", "anna")});
        QCOMPARE(editor.table()->item(0, ApiVariablesEditor::ValueColumn)->text().size(), 8); // dots, not the value
        QVERIFY(editor.secretChanges().isEmpty());
        editor.setValue(0, "new-token");                                  // a new value
        editor.table()->item(1, ApiVariablesEditor::NameColumn)->setText("apiKey"); // renamed only
        editor.removeRow(2);                                              // "old" removed
        const int row = editor.addVariable("fresh", "f");
        editor.setSecret(row, true); // the typed plain value becomes the secret
        QCOMPARE(editor.table()->item(row, ApiVariablesEditor::ValueColumn)->text().size(), 8);
        editor.setSecret(2, true); // "user" (row 2 after the removal): secret now, its plain value goes to the store
        const SecretChanges changes = editor.secretChanges();
        QCOMPARE(changes.write, (QMap<QString, QString>{{"token", "new-token"}, {"fresh", "f"}, {"user", "anna"}}));
        QCOMPARE(changes.rename, (std::vector<std::pair<QString, QString>>{{"key", "apiKey"}}));
        QCOMPARE(changes.remove, QStringList{"old"});
        // No secret value in the variables themselves.
        for (const ApiVariable &v : editor.variables())
            QVERIFY(!v.secret || v.value.isEmpty());
        // Back to plain: the stored value is dropped, the value is typed again.
        editor.setSecret(0, false);
        QVERIFY(editor.table()->item(0, ApiVariablesEditor::ValueColumn)->text().isEmpty());
        QVERIFY(editor.secretChanges().remove.contains("token"));

        MemorySecretStore store;
        QVERIFY(store.write("env/e/key", "K"));
        QVERIFY(store.write("env/e/old", "O"));
        QVERIFY(Api::applySecretChanges(&store, "env/e/", changes));
        QCOMPARE(store.keys(), (QStringList{"env/e/apiKey", "env/e/fresh", "env/e/token", "env/e/user"}));
        QCOMPARE(store.read("env/e/apiKey").value_or(QString()), QStringLiteral("K"));
        QVERIFY(Api::removeSecretScope(&store, "env/e/"));
        QVERIFY(store.keys().isEmpty());
    }

    void environmentsDialog()
    {
        QTemporaryDir dir;
        ApiSecrets secrets(dir.filePath("v.vault"));
        secrets.setKind(ApiSecrets::Kind::Session);
        SecretStore *store = secrets.current();
        QVERIFY(store->write("env/old/token", "x"));
        ApiEnvironments environments;
        environments.globals = {var("base", "https://g")};
        environments.environments = {{"old", "Old", {var("token", {}, true)}}};
        environments.activeId = "old";
        ApiEnvironmentsDialog dialog(environments, &secrets);
        QCOMPARE(dialog.list()->count(), 2);
        dialog.addEnvironment("Dev");
        ApiVariablesEditor *dev = dialog.editorAt(2);
        const int row = dev->addVariable("token", "dev-token");
        dev->setSecret(row, true);
        dialog.list()->setCurrentRow(1);
        dialog.removeEnvironment(); // "Old" with its stored secret
        dialog.editorAt(0)->addVariable("bad name", "x");
        dialog.accept();
        QVERIFY(dialog.result() != QDialog::Accepted); // the invalid name is reported
        dialog.editorAt(0)->removeRow(1);
        dialog.accept();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        const ApiEnvironments edited = dialog.environments();
        QCOMPARE(edited.environments.size(), size_t(1));
        QCOMPARE(edited.environments[0].name, QStringLiteral("Dev"));
        QVERIFY(edited.activeId.isEmpty()); // the active one was deleted
        const QString key = Api::environmentSecretPrefix(edited.environments[0].id) + "token";
        QCOMPARE(store->keys(), QStringList{key});
        QCOMPARE(store->read(key).value_or(QString()), QStringLiteral("dev-token"));
    }

    void managerKeepsGroupVariables()
    {
        QTemporaryDir dir;
        ApiSecrets secrets(dir.filePath("v.vault"));
        secrets.setKind(ApiSecrets::Kind::Session);
        ApiStore store(dir.filePath("apis"));
        ApiNode group = ApiNode::makeGroup("G", {}, "g1");
        group.variables = {var("base", "https://g")};
        ApiNode gone = ApiNode::makeGroup("Gone", {}, "g2");
        gone.variables = {var("key", {}, true)};
        QVERIFY(store.save({group, gone}));
        QVERIFY(secrets.current()->write("group/g2/key", "k"));

        ApiManagerDialog dialog(&store, nullptr, &secrets);
        ApiVariablesEditor *editor = dialog.groupVariables("g1");
        const int row = editor->addVariable("token", "t");
        editor->setSecret(row, true);
        dialog.tree()->setCurrentItem(dialog.tree()->topLevelItem(1));
        dialog.removeItem();
        dialog.accept();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        ApiStore again(dir.filePath("apis"));
        QCOMPARE(again.roots().size(), size_t(1));
        QCOMPARE(again.roots()[0].variables, (std::vector<ApiVariable>{var("base", "https://g"), var("token", {}, true)}));
        QCOMPARE(secrets.current()->keys(), QStringList{"group/g1/token"});
    }

    void vaultPromptsAndMoving()
    {
        QTemporaryDir dir;
        ApiSecrets secrets(dir.filePath("api-secrets.vault"));
        secrets.setVaultParameters(fast());
        QList<ApiSecrets::Prompt> asked;
        QStringList answers;
        QStringList problems;
        secrets.setPasswordPrompt([&](QWidget *, ApiSecrets::Prompt prompt, const QString &problem) -> std::optional<QString> {
            asked << prompt;
            problems << problem;
            if (answers.isEmpty())
                return std::nullopt;
            return answers.takeFirst();
        });
        secrets.setKind(ApiSecrets::Kind::Session);
        QVERIFY(secrets.current()->write("global/a", "1"));
        QVERIFY(secrets.current()->write("env/x/b", "2"));

        // Into the vault: it is created with a new master password.
        answers = {"master-password"};
        QVERIFY(secrets.moveTo(ApiSecrets::Kind::Vault, nullptr));
        QCOMPARE(asked, QList<ApiSecrets::Prompt>{ApiSecrets::Prompt::Create});
        QCOMPARE(secrets.kind(), ApiSecrets::Kind::Vault);
        QVERIFY(QFile::exists(dir.filePath("api-secrets.vault")));
        SecretStore *vault = secrets.open(nullptr); // unlocked: no question
        QCOMPARE(asked.size(), 1);
        QCOMPARE(vault->keys(), (QStringList{"env/x/b", "global/a"}));

        // Locked: asked again; a wrong password is reported in the next question.
        secrets.lock();
        QVERIFY(!secrets.isVaultUnlocked());
        asked.clear();
        answers = {"wrong", "master-password"};
        QVERIFY(secrets.open(nullptr));
        QCOMPARE(asked, (QList<ApiSecrets::Prompt>{ApiSecrets::Prompt::Unlock, ApiSecrets::Prompt::Unlock}));
        QVERIFY(problems.last().contains("wrong"));
        // Cancelled: nothing opens.
        secrets.lock();
        answers.clear();
        QVERIFY(!secrets.open(nullptr));
        QVERIFY(!secrets.lastError().isEmpty());

        // A new master password.
        answers = {"master-password", "another-password"};
        QVERIFY(secrets.changeMasterPassword(nullptr));
        VaultSecretStore check(dir.filePath("api-secrets.vault"), fast());
        QVERIFY(check.unlock("another-password"));
        QCOMPARE(check.read("global/a").value_or(QString()), QStringLiteral("1"));

        // Back to the session: everything moves, the vault is emptied.
        QVERIFY(secrets.moveTo(ApiSecrets::Kind::Session, nullptr));
        QCOMPARE(secrets.current()->keys(), (QStringList{"env/x/b", "global/a"}));
        VaultSecretStore emptied(dir.filePath("api-secrets.vault"), fast());
        QVERIFY(emptied.unlock("another-password"));
        QVERIFY(emptied.keys().isEmpty());

        QCOMPARE(ApiSecrets::kindOf("vault"), ApiSecrets::Kind::Vault);
        QCOMPARE(ApiSecrets::kindOf("nonsense"), ApiSecrets::defaultKind());
        QCOMPARE(ApiSecrets::kindOf(ApiSecrets::keyOf(ApiSecrets::Kind::Session)), ApiSecrets::Kind::Session);
    }

    void masterPasswordDialog()
    {
        MasterPasswordDialog create(ApiSecrets::Prompt::Create, {});
        auto *ok = create.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        QVERIFY(create.findChild<QLabel *>("masterPasswordWarning")); // forgotten = lost
        QVERIFY(!ok->isEnabled());
        create.passwordEdit()->setText("short");
        create.repeatEdit()->setText("short");
        QVERIFY(!ok->isEnabled());
        create.passwordEdit()->setText("long enough");
        create.repeatEdit()->setText("long enougH");
        QVERIFY(!ok->isEnabled());
        create.repeatEdit()->setText("long enough");
        QVERIFY(ok->isEnabled());
        QCOMPARE(create.password(), QStringLiteral("long enough"));

        MasterPasswordDialog unlock(ApiSecrets::Prompt::Unlock, QStringLiteral("The master password is wrong"));
        QVERIFY(!unlock.repeatEdit());
        QCOMPARE(unlock.findChild<QLabel *>("masterPasswordProblem")->text(), QStringLiteral("The master password is wrong"));
        unlock.passwordEdit()->setText("x");
        QVERIFY(unlock.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->isEnabled());
    }
};

QTEST_MAIN(TestApiVariables)
#include "tst_apivariables.moc"
