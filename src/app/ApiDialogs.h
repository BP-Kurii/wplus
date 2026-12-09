#pragma once

#include "ApiDefinitions.h"
#include "ApiImport.h"
#include "ApiVariables.h"

#include <functional>

#include <QSet>

#include <QDialog>
#include <QHash>
#include <QMap>

class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QPlainTextEdit;
class QSpinBox;
class QStackedWidget;
class QTableWidget;
class QTabWidget;
class QWidget;

namespace wplus {

class ApiAuthEditor;
class ApiConnectionEditor;
class ApiExtractEditor;
class ApiTrustStore;
class ApiSecrets;
class ApiVariablesEditor;

// API → <an API with parameters>: one field per parameter, checked while typing (type,
// pattern, required); OK only when every value fits.
class ApiParametersDialog : public QDialog
{
    Q_OBJECT

public:
    ApiParametersDialog(const ApiDefinition &definition, const QMap<QString, QString> &lastValues, QWidget *parent = nullptr);

    QMap<QString, QString> values() const;
    // The field of a parameter (a line edit, or a combo box for true/false).
    QWidget *field(const QString &name) const;

private:
    void check();

    ApiDefinition m_definition;
    std::vector<std::pair<QWidget *, QLabel *>> m_fields; // per parameter: field, problem
    QDialogButtonBox *m_buttons;
};

// API → New from cURL: paste a curl command (prefilled from the clipboard when it holds
// one); OK only when it can be read.
class CurlImportDialog : public QDialog
{
    Q_OBJECT

public:
    explicit CurlImportDialog(QWidget *parent = nullptr);
    QPlainTextEdit *edit() const { return m_edit; }
    // The request read from the command (valid after accept()).
    ApiDefinition definition() const { return m_definition; }
    QStringList warnings() const { return m_warnings; }

public slots:
    void accept() override;

private:
    QPlainTextEdit *m_edit;
    QLabel *m_error;
    ApiDefinition m_definition;
    QStringList m_warnings;
};

// API → Manage APIs: a tree of groups and requests on the left (groups can be
// nested, they become submenus), the selected entry on the right; new request, new
// group, duplicate, delete, import, export, drag and drop to move. OK saves everything.
class ApiManagerDialog : public QDialog
{
    Q_OBJECT

public:
    // `secrets`: where the secret group variables go (null: they cannot be changed).
    ApiManagerDialog(ApiStore *store, QWidget *parent = nullptr, ApiSecrets *secrets = nullptr);

    QTreeWidget *tree() const { return m_tree; }
    // The tree as it is now (with the editor's values).
    std::vector<ApiNode> nodes();
    // For tests and the buttons. New entries go into the selected group, or after the
    // selected request; without a selection to the top level.
    void addRequest();
    void addGroup();
    void duplicateItem();
    void removeItem();
    // As top-level entries: the own format, Postman collections and environments, OpenAPI
    // and Swagger (JSON or YAML). importSummary() tells what came in.
    bool importFile(const QString &path, QString *error = nullptr);
    // Requests from the source code of a Symfony, Flask or FastAPI project.
    bool importProject(const QString &folder, QString *error = nullptr);
    // Adds what an import found and prepares the summary (importSummary()).
    bool applyImport(const ApiImportResult &result, QString *error);
    QString importSummary() const { return m_importSummary; }
    // Where imported environments go (with their secret values); without it they are dropped.
    using EnvironmentImporter = std::function<bool(const std::vector<ApiEnvironment> &, const QHash<QString, QString> &, QString *)>;
    void setEnvironmentImporter(EnvironmentImporter importer) { m_importEnvironments = std::move(importer); }
    bool exportFile(const QString &path, QString *error = nullptr); // the selected entry
    // Adds a request (e.g. read from a curl command) like "New Request"; `notes` are shown.
    void addDefinition(const ApiDefinition &definition, const QStringList &notes = {});
    // The selected request as a curl command (empty for a group).
    QString curlOfCurrent();
    // The variables of a group (created when the group is first shown).
    ApiVariablesEditor *groupVariables(const QString &groupId);
    class ApiBodyEditor *bodyEditor() const { return m_bodyEditor; }
    // The authentication editors (requests: a tab; groups: next to the variables).
    ApiAuthEditor *requestAuth() const { return m_requestAuth; }
    ApiAuthEditor *groupAuth() const { return m_groupAuth; }
    ApiConnectionEditor *requestConnection() const { return m_requestConnection; }
    ApiExtractEditor *extractEditor() const { return m_extractEditor; }
    ApiConnectionEditor *groupConnection() const { return m_groupConnection; }
    // The certificates accepted on first use, shown (and forgotten) in the Connection tab.
    void setTrustStore(ApiTrustStore *trust);

public slots:
    void accept() override;

private:
    QTreeWidgetItem *addItem(const ApiNode &node, QTreeWidgetItem *parent, int index = -1);
    void insertItem(QTreeWidgetItem *item);
    void showItem(QTreeWidgetItem *item);
    void storeEditor(); // the editor's values into m_requests / the item
    ApiNode nodeOf(QTreeWidgetItem *item);
    void addParameterRow(const ApiParameter &parameter);
    void addHeaderRow(const QString &name, const QString &value);
    void updateBodyState();

    ApiStore *m_store;
    ApiSecrets *m_secrets;
    QHash<QString, ApiDefinition> m_requests; // by id
    QHash<QString, std::vector<ApiVariable>> m_groupVariables; // by group id, until an editor exists
    QHash<QString, ApiVariablesEditor *> m_groupEditors;
    QSet<QString> m_storedGroups;       // groups read from the store (their secrets are stored)
    QSet<QString> m_removedWithSecrets; // deleted groups that had secrets
    QStackedWidget *m_groupPart;        // the group's variables
    QTabWidget *m_groupTabs;            // shown for groups: variables, authentication
    ApiAuthEditor *m_requestAuth;
    ApiAuthEditor *m_groupAuth;
    ApiConnectionEditor *m_requestConnection;
    ApiExtractEditor *m_extractEditor;
    ApiConnectionEditor *m_groupConnection;
    QHash<QString, ApiConnection> m_groupConnections; // by group id
    QHash<QString, QString> m_pendingTlsPasswords;    // typed client certificate passwords by node id
    QSet<QString> m_originalTlsPasswords;             // nodes with a stored password at load
    QHash<QString, ApiAuth> m_groupAuths;                      // by group id
    QHash<QString, QMap<QString, QString>> m_pendingSecrets;   // typed auth secrets by node id
    QHash<QString, QStringList> m_originalAuthSecrets;         // stored auth secrets at load, by node id
    QTreeWidgetItem *m_current = nullptr;
    QTreeWidget *m_tree;
    QWidget *m_editor;
    QString m_importSummary;
    EnvironmentImporter m_importEnvironments;
    QWidget *m_requestPart; // hidden for groups
    QLineEdit *m_name;
    QComboBox *m_method;
    QLineEdit *m_url;
    QSpinBox *m_timeout;
    QTabWidget *m_tabs;
    QTableWidget *m_parameters;
    QTableWidget *m_headers;
    class ApiBodyEditor *m_bodyEditor;
    QLabel *m_problems;
};

} // namespace wplus
