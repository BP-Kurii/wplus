#pragma once

#include "ApiSecrets.h"
#include "ApiVariables.h"

#include <QDialog>
#include <QSet>
#include <QWidget>

class QLabel;
class QListWidget;
class QListWidgetItem;
class QStackedWidget;
class QTableWidget;

namespace wplus {

class ApiProxyEditor;

// A table of {{variables}}: name, value, secret. The value of a secret
// one is never shown: it is typed into a password field and goes to the secret store on
// OK of the dialog (secretChanges()).
class ApiVariablesEditor : public QWidget
{
    Q_OBJECT

public:
    enum Column { NameColumn, ValueColumn, SecretColumn };

    explicit ApiVariablesEditor(QWidget *parent = nullptr);

    // `secretsStored`: the secret ones have a value in the store (false for copies).
    void setVariables(const std::vector<ApiVariable> &variables, bool secretsStored = true);
    // The variables as edited; secret ones without a value.
    std::vector<ApiVariable> variables() const;
    // What the store needs to learn (relative names).
    SecretChanges secretChanges() const;
    // Whether a secret variable had a stored value when loaded.
    bool hadSecrets() const { return !m_storedSecrets.isEmpty(); }

    QTableWidget *table() const { return m_table; }
    // For tests and the buttons.
    int addVariable(const QString &name = {}, const QString &value = {}, bool secret = false);
    void setValue(int row, const QString &value); // as typed into the value cell
    void setSecret(int row, bool secret);
    void removeRow(int row);

private:
    void secretToggled(int row);

    QTableWidget *m_table;
    QSet<QString> m_storedSecrets; // names of secret variables with a stored value at load
    bool m_loading = false;
};

// API → Environment → Manage Environments: the global variables and one entry per
// environment (Dev, Test, Prod, ...), each with its variables. OK stores the secret values
// (opening the secret store if needed); the caller saves the environments.
class ApiEnvironmentsDialog : public QDialog
{
    Q_OBJECT

public:
    ApiEnvironmentsDialog(const ApiEnvironments &environments, ApiSecrets *secrets, QWidget *parent = nullptr);

    ApiEnvironments environments() const;
    QListWidget *list() const { return m_list; }
    ApiVariablesEditor *editorAt(int row) const;
    ApiProxyEditor *proxyAt(int row) const; // row 0: for all environments
    // For tests and the buttons.
    void addEnvironment(const QString &name = {});
    void duplicateEnvironment();
    void removeEnvironment();

public slots:
    void accept() override;

private:
    QListWidgetItem *addEntry(const QString &id, const QString &name, const std::vector<ApiVariable> &variables, bool stored,
                              const ApiProxy &proxy);

    ApiSecrets *m_secrets;
    QString m_activeId;
    QSet<QString> m_removedWithSecrets; // environment ids
    QStringList m_removedProxyPasswords; // owners ("global" or environment ids)
    QList<ApiVariablesEditor *> m_variableEditors; // per row of the list
    QList<ApiProxyEditor *> m_proxyEditors;
    QSet<QString> m_originalProxyPasswords;
    QListWidget *m_list;
    QStackedWidget *m_stack;
    QLabel *m_problems;
};

} // namespace wplus
