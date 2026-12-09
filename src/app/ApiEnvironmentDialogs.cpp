#include "ApiEnvironmentDialogs.h"
#include "UiColors.h"

#include "ApiConnectionEditor.h"
#include <QGroupBox>

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QUuid>
#include <QVBoxLayout>

namespace wplus {

namespace {

const QString kHidden = QStringLiteral("••••••••");
constexpr int kIdRole = Qt::UserRole;

bool isSecretRow(const QAbstractItemModel *model, int row)
{
    return model->index(row, ApiVariablesEditor::SecretColumn).data(Qt::CheckStateRole).toInt() == Qt::Checked;
}

// The value cell of a secret variable is a password field that starts empty; an empty
// input keeps the stored value.
class ValueDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QWidget *editor = QStyledItemDelegate::createEditor(parent, option, index);
        if (auto *line = qobject_cast<QLineEdit *>(editor); line && isSecretRow(index.model(), index.row())) {
            line->setEchoMode(QLineEdit::Password);
            line->setPlaceholderText(ApiVariablesEditor::tr("(unchanged)"));
        }
        return editor;
    }
    void setEditorData(QWidget *editor, const QModelIndex &index) const override
    {
        if (isSecretRow(index.model(), index.row())) {
            if (auto *line = qobject_cast<QLineEdit *>(editor))
                line->clear();
            return;
        }
        QStyledItemDelegate::setEditorData(editor, index);
    }
    void setModelData(QWidget *editor, QAbstractItemModel *model, const QModelIndex &index) const override
    {
        auto *line = qobject_cast<QLineEdit *>(editor);
        if (line && isSecretRow(model, index.row())) {
            if (!line->text().isEmpty()) {
                model->setData(index, line->text(), Qt::UserRole);
                model->setData(index, kHidden, Qt::EditRole);
            }
            return;
        }
        QStyledItemDelegate::setModelData(editor, model, index);
    }
};

} // namespace

// ---------------------------------------------------------------- editor

ApiVariablesEditor::ApiVariablesEditor(QWidget *parent)
    : QWidget(parent)
    , m_table(new QTableWidget(0, 3, this))
{
    m_table->setObjectName(QStringLiteral("apiVariables"));
    m_table->setHorizontalHeaderLabels({tr("Name"), tr("Value"), tr("Secret")});
    m_table->horizontalHeader()->setSectionResizeMode(ValueColumn, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(SecretColumn, QHeaderView::ResizeToContents);
    m_table->setColumnWidth(NameColumn, 180);
    m_table->verticalHeader()->hide();
    m_table->setItemDelegateForColumn(ValueColumn, new ValueDelegate(m_table));
    m_table->setToolTip(tr("Use a variable as {{name}} in the URL, the headers or the body. Secret values are kept "
                           "in the secret storage, never in the API files."));
    auto *add = new QPushButton(tr("&Add Variable"), this);
    add->setObjectName(QStringLiteral("addVariable"));
    auto *remove = new QPushButton(tr("Remo&ve Variable"), this);
    remove->setObjectName(QStringLiteral("removeVariable"));
    connect(add, &QPushButton::clicked, this, [this] {
        const int row = addVariable();
        m_table->setCurrentCell(row, NameColumn);
        m_table->editItem(m_table->item(row, NameColumn));
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        if (m_table->currentRow() >= 0)
            removeRow(m_table->currentRow());
    });
    connect(m_table, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (!m_loading && item->column() == SecretColumn)
            secretToggled(item->row());
    });
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(add);
    buttons->addWidget(remove);
    buttons->addStretch();
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_table, 1);
    layout->addLayout(buttons);
}

int ApiVariablesEditor::addVariable(const QString &name, const QString &value, bool secret)
{
    m_loading = true;
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    m_table->setItem(row, NameColumn, new QTableWidgetItem(name));
    m_table->setItem(row, ValueColumn, new QTableWidgetItem(secret ? QString() : value));
    auto *check = new QTableWidgetItem;
    check->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
    check->setCheckState(secret ? Qt::Checked : Qt::Unchecked);
    m_table->setItem(row, SecretColumn, check);
    if (secret && !value.isEmpty()) {
        m_table->item(row, ValueColumn)->setData(Qt::UserRole, value);
        m_table->item(row, ValueColumn)->setText(kHidden);
    }
    m_loading = false;
    return row;
}

void ApiVariablesEditor::setVariables(const std::vector<ApiVariable> &variables, bool secretsStored)
{
    m_table->setRowCount(0);
    m_storedSecrets.clear();
    for (const ApiVariable &v : variables) {
        const int row = addVariable(v.name, v.secret ? QString() : v.value, v.secret);
        if (v.secret && secretsStored) {
            m_storedSecrets.insert(v.name);
            m_table->item(row, NameColumn)->setData(Qt::UserRole, v.name);
            m_table->item(row, ValueColumn)->setText(kHidden);
        }
    }
}

std::vector<ApiVariable> ApiVariablesEditor::variables() const
{
    std::vector<ApiVariable> list;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        ApiVariable v;
        v.name = m_table->item(row, NameColumn)->text().trimmed();
        v.secret = isSecretRow(m_table->model(), row);
        if (!v.secret)
            v.value = m_table->item(row, ValueColumn)->text();
        if (!v.name.isEmpty() || !v.value.isEmpty())
            list.push_back(v);
    }
    return list;
}

SecretChanges ApiVariablesEditor::secretChanges() const
{
    SecretChanges changes;
    QSet<QString> kept;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        if (!isSecretRow(m_table->model(), row))
            continue;
        const QString name = m_table->item(row, NameColumn)->text().trimmed();
        const QString original = m_table->item(row, NameColumn)->data(Qt::UserRole).toString();
        const QVariant typed = m_table->item(row, ValueColumn)->data(Qt::UserRole);
        if (name.isEmpty())
            continue;
        if (!original.isEmpty())
            kept.insert(original);
        if (typed.isValid()) {
            changes.write.insert(name, typed.toString());
            if (!original.isEmpty() && original != name)
                changes.remove << original;
        } else if (!original.isEmpty() && original != name) {
            changes.rename.emplace_back(original, name);
        }
    }
    for (const QString &name : m_storedSecrets)
        if (!kept.contains(name) && !changes.remove.contains(name))
            changes.remove << name;
    changes.remove.sort();
    return changes;
}

void ApiVariablesEditor::setValue(int row, const QString &value)
{
    QTableWidgetItem *item = m_table->item(row, ValueColumn);
    if (isSecretRow(m_table->model(), row)) {
        if (!value.isEmpty()) {
            item->setData(Qt::UserRole, value);
            item->setText(kHidden);
        }
        return;
    }
    item->setText(value);
}

void ApiVariablesEditor::setSecret(int row, bool secret)
{
    m_table->item(row, SecretColumn)->setCheckState(secret ? Qt::Checked : Qt::Unchecked);
}

void ApiVariablesEditor::removeRow(int row)
{
    m_table->removeRow(row);
}

void ApiVariablesEditor::secretToggled(int row)
{
    m_loading = true;
    QTableWidgetItem *value = m_table->item(row, ValueColumn);
    if (isSecretRow(m_table->model(), row)) {
        // The plain value becomes the secret's value (stored on OK).
        const QString text = value->text();
        if (!text.isEmpty()) {
            value->setData(Qt::UserRole, text);
            value->setText(kHidden);
        }
    } else {
        // The stored value is not read back: a plain value is typed again.
        value->setData(Qt::UserRole, QVariant());
        value->setText(QString());
        m_table->item(row, NameColumn)->setData(Qt::UserRole, QVariant());
    }
    m_loading = false;
}

// ---------------------------------------------------------------- environments

ApiEnvironmentsDialog::ApiEnvironmentsDialog(const ApiEnvironments &environments, ApiSecrets *secrets, QWidget *parent)
    : QDialog(parent)
    , m_secrets(secrets)
    , m_activeId(environments.activeId)
    , m_list(new QListWidget(this))
    , m_stack(new QStackedWidget(this))
    , m_problems(new QLabel(this))
{
    setObjectName(QStringLiteral("apiEnvironmentsDialog"));
    setWindowTitle(tr("Manage Environments"));
    m_list->setObjectName(QStringLiteral("apiEnvironments"));
    m_problems->setObjectName(QStringLiteral("apiEnvironmentProblems"));
    m_problems->setStyleSheet(errorStyle(m_problems));
    m_problems->setWordWrap(true);

    addEntry(QString(), tr("All environments"), environments.globals, true, environments.proxy);
    if (environments.proxy.passwordStored)
        m_originalProxyPasswords.insert(QStringLiteral("global"));
    QFont font = m_list->item(0)->font();
    font.setItalic(true);
    m_list->item(0)->setFont(font);
    for (const ApiEnvironment &e : environments.environments) {
        addEntry(e.id, e.name, e.variables, true, e.proxy);
        if (e.proxy.passwordStored)
            m_originalProxyPasswords.insert(e.id);
    }

    const auto button = [this](const QString &text, const char *name, auto slot) {
        auto *b = new QPushButton(text, this);
        b->setObjectName(QString::fromLatin1(name));
        connect(b, &QPushButton::clicked, this, slot);
        return b;
    };
    auto *left = new QWidget(this);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addWidget(m_list, 1);
    auto *listButtons = new QHBoxLayout;
    listButtons->addWidget(button(tr("&New"), "newEnvironment", [this] { addEnvironment(); }));
    listButtons->addWidget(button(tr("D&uplicate"), "duplicateEnvironment", &ApiEnvironmentsDialog::duplicateEnvironment));
    listButtons->addWidget(button(tr("&Delete"), "deleteEnvironment", &ApiEnvironmentsDialog::removeEnvironment));
    leftLayout->addLayout(listButtons);

    auto *note = new QLabel(tr("A variable of the active environment wins over a global one; a variable of a group "
                               "(Manage APIs) wins over both."),
                            this);
    note->setWordWrap(true);
    auto *right = new QWidget(this);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->addWidget(m_stack, 1);
    rightLayout->addWidget(note);

    auto *splitter = new QSplitter(this);
    splitter->addWidget(left);
    splitter->addWidget(right);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({220, 560});
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(splitter, 1);
    layout->addWidget(m_problems);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &ApiEnvironmentsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_list, &QListWidget::currentRowChanged, m_stack, &QStackedWidget::setCurrentIndex);
    m_list->setCurrentRow(0);
    resize(820, 480);
}

QListWidgetItem *ApiEnvironmentsDialog::addEntry(const QString &id, const QString &name,
                                                 const std::vector<ApiVariable> &variables, bool stored, const ApiProxy &proxy)
{
    auto *item = new QListWidgetItem(name);
    item->setData(kIdRole, id);
    if (!id.isEmpty())
        item->setFlags(item->flags() | Qt::ItemIsEditable);
    m_list->addItem(item);
    // A page: the variables, below them the proxy.
    auto *page = new QWidget(this);
    auto *editor = new ApiVariablesEditor(page);
    editor->setVariables(variables, stored);
    auto *proxyBox = new QGroupBox(tr("Proxy"), page);
    auto *proxyEditor = new ApiProxyEditor(id.isEmpty(), proxyBox);
    proxyEditor->setProxy(stored ? proxy : ApiProxy{proxy.kind, proxy.host, proxy.port, proxy.user, false});
    auto *proxyLayout = new QVBoxLayout(proxyBox);
    proxyLayout->addWidget(proxyEditor);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(editor, 1);
    layout->addWidget(proxyBox);
    m_stack->addWidget(page);
    m_variableEditors << editor;
    m_proxyEditors << proxyEditor;
    return item;
}

ApiVariablesEditor *ApiEnvironmentsDialog::editorAt(int row) const
{
    return m_variableEditors.value(row);
}

ApiProxyEditor *ApiEnvironmentsDialog::proxyAt(int row) const
{
    return m_proxyEditors.value(row);
}

void ApiEnvironmentsDialog::addEnvironment(const QString &name)
{
    QListWidgetItem *item = addEntry(QUuid::createUuid().toString(QUuid::WithoutBraces),
                                     name.isEmpty() ? tr("New environment") : name, {}, false, {});
    m_list->setCurrentItem(item);
    if (name.isEmpty())
        m_list->editItem(item);
}

void ApiEnvironmentsDialog::duplicateEnvironment()
{
    const int row = m_list->currentRow();
    if (row < 0)
        return;
    // Secret values are not copied (they would have to be read): they are typed again.
    QListWidgetItem *item = addEntry(QUuid::createUuid().toString(QUuid::WithoutBraces),
                                     tr("%1 (copy)").arg(m_list->item(row)->text()), editorAt(row)->variables(), false,
                                     proxyAt(row)->proxy());
    m_list->setCurrentItem(item);
}

void ApiEnvironmentsDialog::removeEnvironment()
{
    const int row = m_list->currentRow();
    if (row <= 0) // the global variables stay
        return;
    const QString id = m_list->item(row)->data(kIdRole).toString();
    if (editorAt(row)->hadSecrets())
        m_removedWithSecrets.insert(id);
    if (m_originalProxyPasswords.contains(id))
        m_removedProxyPasswords << id;
    QWidget *page = m_stack->widget(row);
    m_stack->removeWidget(page);
    page->deleteLater();
    m_variableEditors.removeAt(row);
    m_proxyEditors.removeAt(row);
    delete m_list->takeItem(row);
    m_list->setCurrentRow(std::min(row, m_list->count() - 1));
}

ApiEnvironments ApiEnvironmentsDialog::environments() const
{
    ApiEnvironments result;
    result.globals = editorAt(0)->variables();
    result.proxy = proxyAt(0)->proxy();
    for (int row = 1; row < m_list->count(); ++row)
        result.environments.push_back({m_list->item(row)->data(kIdRole).toString(), m_list->item(row)->text().trimmed(),
                                       editorAt(row)->variables(), proxyAt(row)->proxy()});
    result.activeId = result.find(m_activeId) ? m_activeId : QString();
    return result;
}

void ApiEnvironmentsDialog::accept()
{
    m_problems->clear();
    // The first problem is shown and its entry selected.
    for (int row = 0; row < m_list->count(); ++row) {
        QStringList problems = Api::validateVariables(editorAt(row)->variables());
        if (row > 0 && m_list->item(row)->text().trimmed().isEmpty())
            problems.prepend(tr("The environment needs a name."));
        if (!problems.isEmpty()) {
            m_list->setCurrentRow(row);
            m_problems->setText(problems.join(QLatin1Char('\n')));
            return;
        }
    }
    // Proxy passwords: typed ones written, unused or deleted ones removed.
    QHash<QString, QString> proxyWrites;
    QStringList proxyRemoves = m_removedProxyPasswords;
    for (int row = 0; row < m_list->count(); ++row) {
        const QString owner = row == 0 ? QStringLiteral("global") : m_list->item(row)->data(kIdRole).toString();
        if (const QString typed = proxyAt(row)->typedPassword(); !typed.isEmpty() && proxyAt(row)->proxy().passwordStored)
            proxyWrites.insert(owner, typed);
        else if (m_originalProxyPasswords.contains(owner) && !proxyAt(row)->proxy().passwordStored)
            proxyRemoves << owner;
    }
    bool secretsChange = !m_removedWithSecrets.isEmpty() || !proxyWrites.isEmpty() || !proxyRemoves.isEmpty();
    for (int row = 0; row < m_list->count(); ++row)
        secretsChange = secretsChange || !editorAt(row)->secretChanges().isEmpty();
    if (secretsChange) {
        SecretStore *store = m_secrets ? m_secrets->open(this) : nullptr;
        if (!store) {
            m_problems->setText(tr("The secret values could not be stored: %1")
                                    .arg(m_secrets ? m_secrets->lastError() : tr("no secret storage")));
            return;
        }
        QString error;
        bool ok = true;
        for (const QString &id : m_removedWithSecrets)
            ok = ok && Api::removeSecretScope(store, Api::environmentSecretPrefix(id), &error);
        for (int row = 0; row < m_list->count() && ok; ++row) {
            const QString id = m_list->item(row)->data(kIdRole).toString();
            const QString prefix = id.isEmpty() ? Api::globalSecretPrefix() : Api::environmentSecretPrefix(id);
            ok = Api::applySecretChanges(store, prefix, editorAt(row)->secretChanges(), &error);
        }
        for (auto it = proxyWrites.cbegin(); it != proxyWrites.cend() && ok; ++it)
            ok = store->write(Api::proxyPasswordKey(it.key()), it.value());
        for (const QString &owner : std::as_const(proxyRemoves))
            ok = ok && store->remove(Api::proxyPasswordKey(owner));
        if (!ok && error.isEmpty())
            error = store->lastError();
        if (!ok) {
            m_problems->setText(tr("The secret values could not be stored: %1").arg(error));
            return;
        }
    }
    QDialog::accept();
}

} // namespace wplus
