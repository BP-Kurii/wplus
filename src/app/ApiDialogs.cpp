#include "ApiDialogs.h"
#include "UiColors.h"

#include "ApiAuth.h"
#include "ApiAuthEditor.h"
#include "ApiBodyEditor.h"
#include "ApiConnection.h"
#include "ApiConnectionEditor.h"
#include "ApiExtract.h"
#include "ApiImport.h"
#include "ApiProjectImport.h"
#include "ApiCurl.h"
#include "ApiEnvironmentDialogs.h"
#include "ApiSecrets.h"
#include "ApiVariables.h"
#include <QStackedWidget>

#include <QCheckBox>
#include <QGuiApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QUuid>
#include <QVBoxLayout>

#include <functional>
#include <QGridLayout>
#include <QFontDatabase>
#include <QTreeWidget>
#include <QStyle>

namespace wplus {

namespace {

enum ParameterColumn { NameColumn, TypeColumn, RequiredColumn, PatternColumn, DefaultColumn, DescriptionColumn };

QString typeName(ApiParameter::Type type)
{
    switch (type) {
    case ApiParameter::Type::Text: return ApiManagerDialog::tr("Text");
    case ApiParameter::Type::Integer: return ApiManagerDialog::tr("Whole number");
    case ApiParameter::Type::Number: return ApiManagerDialog::tr("Number");
    case ApiParameter::Type::Boolean: return ApiManagerDialog::tr("true/false");
    }
    return {};
}

} // namespace

// ---------------------------------------------------------------- parameters

ApiParametersDialog::ApiParametersDialog(const ApiDefinition &definition, const QMap<QString, QString> &lastValues, QWidget *parent)
    : QDialog(parent)
    , m_definition(definition)
    , m_buttons(new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this))
{
    setObjectName(QStringLiteral("apiParametersDialog"));
    setWindowTitle(definition.name);
    auto *form = new QFormLayout;
    for (const ApiParameter &p : definition.parameters) {
        const QString value = lastValues.value(p.name, p.defaultValue);
        QWidget *field = nullptr;
        if (p.type == ApiParameter::Type::Boolean) {
            auto *box = new QComboBox(this);
            if (!p.required)
                box->addItem(QString());
            box->addItems({QStringLiteral("true"), QStringLiteral("false")});
            box->setCurrentText(value.isEmpty() && p.required ? QStringLiteral("true") : value);
            connect(box, &QComboBox::currentTextChanged, this, &ApiParametersDialog::check);
            field = box;
        } else {
            auto *edit = new QLineEdit(value, this);
            edit->setPlaceholderText(p.pattern.isEmpty() ? typeName(p.type) : p.pattern);
            connect(edit, &QLineEdit::textChanged, this, &ApiParametersDialog::check);
            field = edit;
        }
        field->setObjectName(QStringLiteral("parameter:") + p.name);
        field->setToolTip(p.description);
        auto *problem = new QLabel(this);
        problem->setStyleSheet(errorStyle(problem));
        auto *row = new QVBoxLayout;
        row->setSpacing(1);
        row->addWidget(field);
        row->addWidget(problem);
        form->addRow(QStringLiteral("%1%2").arg(p.name, p.required ? QStringLiteral(" *") : QString()), row);
        m_fields.emplace_back(field, problem);
    }
    auto *layout = new QVBoxLayout(this);
    auto *info = new QLabel(QStringLiteral("%1  %2").arg(definition.method, definition.url), this);
    info->setTextFormat(Qt::PlainText);
    info->setWordWrap(true);
    layout->addWidget(info);
    layout->addLayout(form);
    layout->addWidget(m_buttons);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    check();
}

QWidget *ApiParametersDialog::field(const QString &name) const
{
    for (size_t i = 0; i < m_definition.parameters.size(); ++i) {
        if (m_definition.parameters[i].name == name)
            return m_fields[i].first;
    }
    return nullptr;
}

QMap<QString, QString> ApiParametersDialog::values() const
{
    QMap<QString, QString> values;
    for (size_t i = 0; i < m_definition.parameters.size(); ++i) {
        QWidget *field = m_fields[i].first;
        if (auto *edit = qobject_cast<QLineEdit *>(field))
            values.insert(m_definition.parameters[i].name, edit->text().trimmed());
        else if (auto *box = qobject_cast<QComboBox *>(field))
            values.insert(m_definition.parameters[i].name, box->currentText());
    }
    return values;
}

void ApiParametersDialog::check()
{
    const QMap<QString, QString> current = values();
    bool ok = true;
    for (size_t i = 0; i < m_definition.parameters.size(); ++i) {
        const ApiParameter &p = m_definition.parameters[i];
        const QString why = Api::checkValue(p, current.value(p.name));
        m_fields[i].second->setText(why);
        m_fields[i].second->setVisible(!why.isEmpty());
        ok = ok && why.isEmpty();
    }
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(ok);
}

// ---------------------------------------------------------------- curl

CurlImportDialog::CurlImportDialog(QWidget *parent)
    : QDialog(parent)
    , m_edit(new QPlainTextEdit(this))
    , m_error(new QLabel(this))
{
    setObjectName(QStringLiteral("curlImportDialog"));
    setWindowTitle(tr("New API from cURL"));
    m_edit->setObjectName(QStringLiteral("curlCommand"));
    m_edit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_edit->setPlaceholderText(QStringLiteral("curl -X POST 'https://api.example.org/users' -H 'Content-Type: application/json' -d '{\"name\": \"Anna\"}'"));
    const QString clip = QGuiApplication::clipboard()->text();
    if (ApiCurl::looksLikeCurl(clip))
        m_edit->setPlainText(clip.trimmed());
    m_error->setObjectName(QStringLiteral("curlError"));
    m_error->setStyleSheet(errorStyle(m_error));
    m_error->setWordWrap(true);
    auto *help = new QLabel(tr("Paste a curl command, e.g. from the API documentation or a browser's \"Copy as cURL\" "
                               "(bash, cmd or PowerShell)."),
                            this);
    help->setWordWrap(true);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(help);
    layout->addWidget(m_edit, 1);
    layout->addWidget(m_error);
    layout->addWidget(buttons);
    resize(720, 360);
    connect(buttons, &QDialogButtonBox::accepted, this, &CurlImportDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void CurlImportDialog::accept()
{
    const ApiCurl::ParseResult result = ApiCurl::parse(m_edit->toPlainText());
    if (!result.ok) {
        m_error->setText(result.error);
        return;
    }
    m_definition = result.definition;
    m_warnings = result.warnings;
    QDialog::accept();
}

// ---------------------------------------------------------------- manager

namespace {

constexpr int kIdRole = Qt::UserRole + 1;
constexpr int kGroupRole = Qt::UserRole + 2;

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

} // namespace

ApiManagerDialog::ApiManagerDialog(ApiStore *store, QWidget *parent, ApiSecrets *secrets)
    : QDialog(parent)
    , m_store(store)
    , m_secrets(secrets)
    , m_groupPart(new QStackedWidget(this))
    , m_groupTabs(new QTabWidget(this))
    , m_requestAuth(new ApiAuthEditor(this))
    , m_groupAuth(new ApiAuthEditor(this))
    , m_requestConnection(new ApiConnectionEditor(this))
    , m_extractEditor(new ApiExtractEditor(this))
    , m_groupConnection(new ApiConnectionEditor(this))
    , m_tree(new QTreeWidget(this))
    , m_editor(new QWidget(this))
    , m_requestPart(new QWidget(this))
    , m_name(new QLineEdit(this))
    , m_method(new QComboBox(this))
    , m_url(new QLineEdit(this))
    , m_timeout(new QSpinBox(this))
    , m_tabs(new QTabWidget(this))
    , m_parameters(new QTableWidget(0, 6, this))
    , m_headers(new QTableWidget(0, 2, this))
    , m_bodyEditor(new ApiBodyEditor(this))
    , m_problems(new QLabel(this))
{
    setObjectName(QStringLiteral("apiManagerDialog"));
    setWindowTitle(tr("Manage APIs"));
    for (auto [widget, name] : {std::pair<QWidget *, const char *>{m_tree, "apiTree"}, {m_name, "apiName"}, {m_method, "apiMethod"},
                                {m_url, "apiUrl"}, {m_timeout, "apiTimeout"}, {m_parameters, "apiParameters"},
                                {m_headers, "apiHeaders"},
                                {m_problems, "apiProblems"}})
        widget->setObjectName(QString::fromLatin1(name));

    // Left: the tree and its buttons.
    m_tree->setHeaderHidden(true);
    m_tree->setDragDropMode(QAbstractItemView::InternalMove);
    m_tree->setDefaultDropAction(Qt::MoveAction);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    auto *left = new QWidget(this);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addWidget(m_tree, 1);
    auto *treeButtons = new QGridLayout;
    const auto button = [this](const QString &text, const char *name, auto slot) {
        auto *b = new QPushButton(text, this);
        b->setObjectName(QString::fromLatin1(name));
        connect(b, &QPushButton::clicked, this, slot);
        return b;
    };
    treeButtons->addWidget(button(tr("New &Request"), "newApi", &ApiManagerDialog::addRequest), 0, 0);
    treeButtons->addWidget(button(tr("New &Group"), "newGroup", &ApiManagerDialog::addGroup), 0, 1);
    treeButtons->addWidget(button(tr("D&uplicate"), "duplicateApi", &ApiManagerDialog::duplicateItem), 1, 0);
    treeButtons->addWidget(button(tr("&Delete"), "deleteApi", &ApiManagerDialog::removeItem), 1, 1);
    treeButtons->addWidget(button(tr("From c&URL..."), "fromCurl", [this] {
        CurlImportDialog dialog(this);
        if (dialog.exec() == QDialog::Accepted)
            addDefinition(dialog.definition(), dialog.warnings());
    }), 3, 0);
    treeButtons->addWidget(button(tr("&Copy as cURL"), "copyCurl", [this] {
        const QString command = curlOfCurrent();
        if (!command.isEmpty())
            QGuiApplication::clipboard()->setText(command);
    }), 3, 1);
    treeButtons->addWidget(button(tr("&Import..."), "importApis", [this] {
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Import APIs"), {},
            tr("API definitions, Postman, OpenAPI (*.json *.yaml *.yml);;All files (*)"));
        if (path.isEmpty())
            return;
        QString error;
        if (!importFile(path, &error))
            QMessageBox::warning(this, tr("Import APIs"), error);
        else if (!m_importSummary.isEmpty())
            QMessageBox::information(this, tr("Import APIs"), m_importSummary);
    }), 2, 0);
    // From the source code of a web project.
    treeButtons->addWidget(button(tr("From Pro&ject..."), "importProject", [this] {
        const QString folder = QFileDialog::getExistingDirectory(this, tr("Import APIs from a Symfony, Flask or FastAPI project"));
        if (folder.isEmpty())
            return;
        QString error;
        if (!importProject(folder, &error))
            QMessageBox::warning(this, tr("Import APIs"), error);
        else if (!m_importSummary.isEmpty())
            QMessageBox::information(this, tr("Import APIs"), m_importSummary);
    }), 4, 0);
    treeButtons->addWidget(button(tr("&Export..."), "exportApis", [this] {
        if (!m_tree->currentItem())
            return;
        storeEditor();
        const QString suggested = ApiStore::fileNameFor(m_tree->currentItem()->text(0), {});
        const QString path = QFileDialog::getSaveFileName(this, tr("Export APIs"), suggested, tr("API definitions (*.json)"));
        QString error;
        if (!path.isEmpty() && !exportFile(path, &error))
            QMessageBox::warning(this, tr("Export APIs"), error);
    }), 2, 1);
    leftLayout->addLayout(treeButtons);

    // Right: the selected entry (a group shows only its name).
    m_method->addItems(ApiDefinition::methods());
    m_url->setPlaceholderText(QStringLiteral("https://api.example.org/users/{id}"));
    m_timeout->setRange(1, 3600);
    m_timeout->setSuffix(tr(" s"));
    auto *nameForm = new QFormLayout;
    nameForm->addRow(tr("&Name:"), m_name);
    auto *form = new QFormLayout;
    auto *request = new QHBoxLayout;
    request->addWidget(m_method);
    request->addWidget(m_url, 1);
    form->addRow(tr("Request:"), request); // a layout has no buddy: no & shortcut
    form->addRow(tr("&Timeout:"), m_timeout);

    m_parameters->setHorizontalHeaderLabels({tr("Name"), tr("Type"), tr("Required"), tr("Pattern (RegEx)"), tr("Default"), tr("Description")});
    m_parameters->horizontalHeader()->setStretchLastSection(true);
    m_parameters->verticalHeader()->hide();
    auto *parameterPage = new QWidget(this);
    auto *parameterLayout = new QVBoxLayout(parameterPage);
    auto *parameterHelp = new QLabel(tr("Use a parameter as {name} in the URL, a header or the body; parameters without a "
                                        "placeholder are added to the URL as query parameters."),
                                     parameterPage);
    parameterHelp->setWordWrap(true);
    parameterLayout->addWidget(parameterHelp);
    parameterLayout->addWidget(m_parameters, 1);
    auto *parameterButtons = new QHBoxLayout;
    parameterButtons->addWidget(button(tr("Add &Parameter"), "addParameter", [this] { addParameterRow({}); }));
    parameterButtons->addWidget(button(tr("Remove Parameter"), "removeParameter", [this] {
        if (m_parameters->currentRow() >= 0)
            m_parameters->removeRow(m_parameters->currentRow());
    }));
    parameterButtons->addStretch();
    parameterLayout->addLayout(parameterButtons);

    m_headers->setHorizontalHeaderLabels({tr("Header"), tr("Value")});
    m_headers->horizontalHeader()->setStretchLastSection(true);
    m_headers->verticalHeader()->hide();
    auto *headerPage = new QWidget(this);
    auto *headerLayout = new QVBoxLayout(headerPage);
    auto *secretHint = new QLabel(tr("Headers are stored as plain text in the API file and are included when exporting. "
                                     "Put tokens into a secret variable (Environments, or a group) and write {{token}} here."),
                                  headerPage);
    secretHint->setWordWrap(true);
    headerLayout->addWidget(secretHint);
    headerLayout->addWidget(m_headers, 1);
    auto *headerButtons = new QHBoxLayout;
    headerButtons->addWidget(button(tr("Add &Header"), "addHeader", [this] { addHeaderRow({}, {}); }));
    headerButtons->addWidget(button(tr("Remove Header"), "removeHeader", [this] {
        if (m_headers->currentRow() >= 0)
            m_headers->removeRow(m_headers->currentRow());
    }));
    headerButtons->addStretch();
    headerLayout->addLayout(headerButtons);


    m_tabs->addTab(parameterPage, tr("&Parameters"));
    m_tabs->addTab(headerPage, tr("&Headers"));
    m_tabs->addTab(m_bodyEditor, tr("&Body"));
    m_requestAuth->setObjectName(QStringLiteral("apiRequestAuth"));
    m_tabs->addTab(m_requestAuth, tr("&Authorization"));
    m_requestConnection->setObjectName(QStringLiteral("apiRequestConnection"));
    m_tabs->addTab(m_requestConnection, tr("&Connection"));
    m_extractEditor->setObjectName(QStringLiteral("apiExtractEditor"));
    m_tabs->addTab(m_extractEditor, tr("E&xtract Values"));
    auto *requestLayout = new QVBoxLayout(m_requestPart);
    requestLayout->setContentsMargins(0, 0, 0, 0);
    requestLayout->addLayout(form);
    requestLayout->addWidget(m_tabs, 1);
    m_problems->setStyleSheet(errorStyle(m_problems));
    m_problems->setWordWrap(true);
    auto *editorLayout = new QVBoxLayout(m_editor);
    editorLayout->setContentsMargins(0, 0, 0, 0);
    editorLayout->addLayout(nameForm);
    editorLayout->addWidget(m_requestPart, 1);
    m_groupPart->setObjectName(QStringLiteral("apiGroupVariables"));
    m_groupAuth->setObjectName(QStringLiteral("apiGroupAuth"));
    m_groupTabs->addTab(m_groupPart, tr("&Variables"));
    m_groupTabs->addTab(m_groupAuth, tr("&Authorization"));
    m_groupConnection->setObjectName(QStringLiteral("apiGroupConnection"));
    m_groupTabs->addTab(m_groupConnection, tr("&Connection"));
    editorLayout->addWidget(m_groupTabs, 1);
    for (ApiAuthEditor *editor : {m_requestAuth, m_groupAuth}) {
        connect(editor, &ApiAuthEditor::forgetTokenRequested, this, [this] {
            if (!m_current || !m_secrets)
                return;
            if (SecretStore *store = m_secrets->open(this))
                ApiOAuth::forget(m_current->data(0, kIdRole).toString(), store);
        });
    }
    editorLayout->addWidget(m_problems);

    auto *splitter = new QSplitter(this);
    splitter->addWidget(left);
    splitter->addWidget(m_editor);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({280, 700});
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(splitter, 1);
    layout->addWidget(buttons);
    resize(1000, 620);

    connect(buttons, &QDialogButtonBox::accepted, this, &ApiManagerDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        storeEditor();
        showItem(item);
    });
    connect(m_method, &QComboBox::currentTextChanged, this, &ApiManagerDialog::updateBodyState);
    connect(m_name, &QLineEdit::textEdited, this, [this](const QString &text) {
        if (m_current)
            m_current->setText(0, text);
    });

    for (const ApiNode &node : store->roots())
        addItem(node, nullptr);
    for (auto it = m_groupVariables.cbegin(); it != m_groupVariables.cend(); ++it)
        m_storedGroups.insert(it.key());
    for (auto it = m_requests.cbegin(); it != m_requests.cend(); ++it)
        if (!it->auth.storedSecrets.isEmpty())
            m_originalAuthSecrets.insert(it.key(), it->auth.storedSecrets);
    for (auto it = m_groupAuths.cbegin(); it != m_groupAuths.cend(); ++it)
        if (!it->storedSecrets.isEmpty())
            m_originalAuthSecrets.insert(it.key(), it->storedSecrets);
    for (auto it = m_requests.cbegin(); it != m_requests.cend(); ++it)
        if (it->connection.passwordStored)
            m_originalTlsPasswords.insert(it.key());
    for (auto it = m_groupConnections.cbegin(); it != m_groupConnections.cend(); ++it)
        if (it->passwordStored)
            m_originalTlsPasswords.insert(it.key());
    m_groupTabs->hide();
    m_tree->expandAll();
    if (m_tree->topLevelItemCount() > 0)
        m_tree->setCurrentItem(m_tree->topLevelItem(0));
    else
        showItem(nullptr);
}

QTreeWidgetItem *ApiManagerDialog::addItem(const ApiNode &node, QTreeWidgetItem *parent, int index)
{
    auto *item = new QTreeWidgetItem({node.name()});
    item->setData(0, kIdRole, node.id());
    item->setData(0, kGroupRole, node.group);
    item->setIcon(0, style()->standardIcon(node.group ? QStyle::SP_DirIcon : QStyle::SP_FileIcon));
    // Only groups take dropped entries.
    Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled;
    if (node.group)
        flags |= Qt::ItemIsDropEnabled;
    item->setFlags(flags);
    if (!node.group)
        m_requests.insert(node.id(), node.api);
    else {
        m_groupVariables.insert(node.id(), node.variables);
        m_groupAuths.insert(node.id(), node.api.auth);
        m_groupConnections.insert(node.id(), node.api.connection);
    }
    QTreeWidgetItem *container = parent ? parent : m_tree->invisibleRootItem();
    if (index < 0 || index > container->childCount())
        container->addChild(item);
    else
        container->insertChild(index, item);
    for (const ApiNode &child : node.children)
        addItem(child, item);
    return item;
}

void ApiManagerDialog::insertItem(QTreeWidgetItem *item)
{
    QTreeWidgetItem *current = m_tree->currentItem();
    if (current && current->data(0, kGroupRole).toBool()) {
        current->addChild(item);
        current->setExpanded(true);
    } else if (current) {
        QTreeWidgetItem *container = current->parent() ? current->parent() : m_tree->invisibleRootItem();
        container->insertChild(container->indexOfChild(current) + 1, item);
    } else {
        m_tree->addTopLevelItem(item);
    }
    m_tree->setCurrentItem(item);
    m_name->setFocus();
    m_name->selectAll();
}

void ApiManagerDialog::addRequest()
{
    storeEditor();
    ApiDefinition d;
    d.id = newId();
    d.name = tr("New API");
    d.url = QStringLiteral("https://");
    ApiNode node = ApiNode::request(d);
    QTreeWidgetItem *item = addItem(node, nullptr);
    m_tree->invisibleRootItem()->removeChild(item);
    insertItem(item);
}

void ApiManagerDialog::addDefinition(const ApiDefinition &definition, const QStringList &notes)
{
    storeEditor();
    ApiDefinition d = definition;
    if (d.id.isEmpty() || m_requests.contains(d.id))
        d.id = newId();
    QTreeWidgetItem *item = addItem(ApiNode::request(d), nullptr);
    m_tree->invisibleRootItem()->removeChild(item);
    insertItem(item);
    if (!notes.isEmpty())
        m_problems->setText(notes.join(QLatin1Char('\n')));
}

QString ApiManagerDialog::curlOfCurrent()
{
    storeEditor();
    QTreeWidgetItem *current = m_tree->currentItem();
    if (!current || current->data(0, kGroupRole).toBool())
        return {};
    ApiDefinition d = m_requests.value(current->data(0, kIdRole).toString());
    d.name = current->text(0);
    return ApiCurl::toCommand(d);
}

void ApiManagerDialog::addGroup()
{
    storeEditor();
    QTreeWidgetItem *item = addItem(ApiNode::makeGroup(tr("New Group")), nullptr);
    m_tree->invisibleRootItem()->removeChild(item);
    insertItem(item);
}

void ApiManagerDialog::duplicateItem()
{
    storeEditor();
    QTreeWidgetItem *current = m_tree->currentItem();
    if (!current)
        return;
    // A copy with new ids, below the original.
    std::function<void(ApiNode &)> renew = [&renew](ApiNode &node) {
        node.api.id = newId();
        node.api.auth.storedSecrets.clear(); // the copy has no stored secrets (typed again)
        node.api.connection.passwordStored = false;
        for (ApiNode &child : node.children)
            renew(child);
    };
    ApiNode copy = nodeOf(current);
    renew(copy);
    copy.api.name = tr("%1 (copy)").arg(copy.name());
    QTreeWidgetItem *parent = current->parent();
    const int index = (parent ? parent : m_tree->invisibleRootItem())->indexOfChild(current) + 1;
    QTreeWidgetItem *item = addItem(copy, parent, index);
    item->setExpanded(true);
    m_tree->setCurrentItem(item);
}

void ApiManagerDialog::removeItem()
{
    QTreeWidgetItem *current = m_tree->currentItem();
    if (!current)
        return;
    std::function<void(QTreeWidgetItem *)> forget = [&](QTreeWidgetItem *item) {
        const QString id = item->data(0, kIdRole).toString();
        m_requests.remove(id);
        if (item->data(0, kGroupRole).toBool()) {
            bool secrets = false;
            if (ApiVariablesEditor *editor = m_groupEditors.take(id)) {
                secrets = editor->hadSecrets();
                m_groupPart->removeWidget(editor);
                editor->deleteLater();
            } else {
                for (const ApiVariable &v : m_groupVariables.value(id))
                    secrets = secrets || v.secret;
            }
            m_groupVariables.remove(id);
            m_groupAuths.remove(id);
            m_groupConnections.remove(id);
            if (secrets && m_storedGroups.contains(id))
                m_removedWithSecrets.insert(id);
        }
        for (int i = 0; i < item->childCount(); ++i)
            forget(item->child(i));
    };
    forget(current);
    m_current = nullptr; // nothing to store: it is gone
    delete current;
    showItem(m_tree->currentItem());
}

ApiNode ApiManagerDialog::nodeOf(QTreeWidgetItem *item)
{
    const QString id = item->data(0, kIdRole).toString();
    if (!item->data(0, kGroupRole).toBool()) {
        ApiDefinition d = m_requests.value(id);
        d.name = item->text(0);
        return ApiNode::request(d);
    }
    std::vector<ApiNode> children;
    for (int i = 0; i < item->childCount(); ++i)
        children.push_back(nodeOf(item->child(i)));
    ApiNode group = ApiNode::makeGroup(item->text(0), std::move(children), id);
    const ApiVariablesEditor *editor = m_groupEditors.value(id);
    group.variables = editor ? editor->variables() : m_groupVariables.value(id);
    group.api.auth = m_groupAuths.value(id);
    group.api.connection = m_groupConnections.value(id);
    return group;
}

void ApiManagerDialog::setTrustStore(ApiTrustStore *trust)
{
    m_requestConnection->setTrustStore(trust);
    m_groupConnection->setTrustStore(trust);
}

ApiVariablesEditor *ApiManagerDialog::groupVariables(const QString &groupId)
{
    if (ApiVariablesEditor *editor = m_groupEditors.value(groupId))
        return editor;
    auto *editor = new ApiVariablesEditor(m_groupPart);
    editor->setVariables(m_groupVariables.value(groupId), m_storedGroups.contains(groupId));
    m_groupPart->addWidget(editor);
    m_groupEditors.insert(groupId, editor);
    return editor;
}

std::vector<ApiNode> ApiManagerDialog::nodes()
{
    storeEditor();
    std::vector<ApiNode> roots;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        roots.push_back(nodeOf(m_tree->topLevelItem(i)));
    return roots;
}

void ApiManagerDialog::addParameterRow(const ApiParameter &p)
{
    const int row = m_parameters->rowCount();
    m_parameters->insertRow(row);
    m_parameters->setItem(row, NameColumn, new QTableWidgetItem(p.name));
    auto *type = new QComboBox(m_parameters);
    for (const auto t : {ApiParameter::Type::Text, ApiParameter::Type::Integer, ApiParameter::Type::Number, ApiParameter::Type::Boolean})
        type->addItem(typeName(t), int(t));
    type->setCurrentIndex(type->findData(int(p.type)));
    m_parameters->setCellWidget(row, TypeColumn, type);
    auto *required = new QTableWidgetItem;
    required->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
    required->setCheckState(p.required ? Qt::Checked : Qt::Unchecked);
    m_parameters->setItem(row, RequiredColumn, required);
    m_parameters->setItem(row, PatternColumn, new QTableWidgetItem(p.pattern));
    m_parameters->setItem(row, DefaultColumn, new QTableWidgetItem(p.defaultValue));
    m_parameters->setItem(row, DescriptionColumn, new QTableWidgetItem(p.description));
}

void ApiManagerDialog::addHeaderRow(const QString &name, const QString &value)
{
    const int row = m_headers->rowCount();
    m_headers->insertRow(row);
    m_headers->setItem(row, 0, new QTableWidgetItem(name));
    m_headers->setItem(row, 1, new QTableWidgetItem(value));
}

void ApiManagerDialog::updateBodyState()
{
    const bool body = m_method->currentText() == QLatin1String("POST") || m_method->currentText() == QLatin1String("PUT")
                      || m_method->currentText() == QLatin1String("PATCH");
    m_tabs->setTabEnabled(2, body);
}

void ApiManagerDialog::showItem(QTreeWidgetItem *item)
{
    m_current = item;
    m_editor->setEnabled(item != nullptr);
    m_parameters->setRowCount(0);
    m_headers->setRowCount(0);
    m_problems->clear();
    if (!item) {
        m_name->clear();
        m_url->clear();
        m_bodyEditor->load({});
        return;
    }
    m_name->setText(item->text(0));
    const bool group = item->data(0, kGroupRole).toBool();
    m_requestPart->setVisible(!group);
    m_groupTabs->setVisible(group);
    const QString id = item->data(0, kIdRole).toString();
    if (group) {
        m_groupPart->setCurrentWidget(groupVariables(id));
        m_groupAuth->setAuth(m_groupAuths.value(id), m_pendingSecrets.value(id), !item->parent());
        m_groupConnection->setConnection(m_groupConnections.value(id), m_pendingTlsPasswords.contains(id), !item->parent());
        return;
    }
    m_requestAuth->setAuth(m_requests.value(id).auth, m_pendingSecrets.value(id), !item->parent());
    m_requestConnection->setConnection(m_requests.value(id).connection, m_pendingTlsPasswords.contains(id), !item->parent());
    // The requests that can run first: all others, in tree order.
    std::vector<std::pair<QString, QString>> others;
    std::function<void(QTreeWidgetItem *)> collectRequests = [&](QTreeWidgetItem *node) {
        for (int i = 0; i < node->childCount(); ++i) {
            QTreeWidgetItem *child = node->child(i);
            if (!child->data(0, kGroupRole).toBool() && child->data(0, kIdRole).toString() != id)
                others.emplace_back(child->data(0, kIdRole).toString(), child->text(0));
            collectRequests(child);
        }
    };
    collectRequests(m_tree->invisibleRootItem());
    m_extractEditor->setRequests(others);
    m_extractEditor->load(m_requests.value(id));
    const ApiDefinition d = m_requests.value(item->data(0, kIdRole).toString());
    m_method->setCurrentText(d.method);
    m_url->setText(d.url);
    m_timeout->setValue(d.timeoutSeconds);
    for (const ApiParameter &p : d.parameters)
        addParameterRow(p);
    for (const auto &[name, value] : d.headers)
        addHeaderRow(name, value);
    m_bodyEditor->load(d);
    updateBodyState();
}

void ApiManagerDialog::storeEditor()
{
    if (!m_current)
        return;
    m_current->setText(0, m_name->text().trimmed());
    const QString currentId = m_current->data(0, kIdRole).toString();
    ApiAuthEditor *authEditor = m_current->data(0, kGroupRole).toBool() ? m_groupAuth : m_requestAuth;
    const QMap<QString, QString> typed = authEditor->typedSecrets();
    for (auto it = typed.cbegin(); it != typed.cend(); ++it)
        m_pendingSecrets[currentId].insert(it.key(), it.value());
    ApiConnectionEditor *connectionEditor = m_current->data(0, kGroupRole).toBool() ? m_groupConnection : m_requestConnection;
    if (const QString password = connectionEditor->typedPassword(); !password.isEmpty())
        m_pendingTlsPasswords.insert(currentId, password);
    if (m_current->data(0, kGroupRole).toBool()) {
        m_groupAuths[currentId] = authEditor->auth();
        m_groupConnections[currentId] = connectionEditor->connection();
        return;
    }
    ApiDefinition &d = m_requests[currentId];
    d.auth = authEditor->auth();
    d.connection = connectionEditor->connection();
    m_extractEditor->storeInto(d);
    d.name = m_name->text().trimmed();
    d.method = m_method->currentText();
    d.url = m_url->text().trimmed();
    d.timeoutSeconds = m_timeout->value();
    d.parameters.clear();
    const auto text = [](QTableWidget *table, int row, int column) {
        const QTableWidgetItem *item = table->item(row, column);
        return item ? item->text().trimmed() : QString();
    };
    for (int row = 0; row < m_parameters->rowCount(); ++row) {
        ApiParameter p;
        p.name = text(m_parameters, row, NameColumn);
        if (p.name.isEmpty())
            continue;
        if (auto *type = qobject_cast<QComboBox *>(m_parameters->cellWidget(row, TypeColumn)))
            p.type = ApiParameter::Type(type->currentData().toInt());
        p.required = m_parameters->item(row, RequiredColumn) && m_parameters->item(row, RequiredColumn)->checkState() == Qt::Checked;
        p.pattern = text(m_parameters, row, PatternColumn);
        p.defaultValue = text(m_parameters, row, DefaultColumn);
        p.description = text(m_parameters, row, DescriptionColumn);
        d.parameters.push_back(p);
    }
    d.headers.clear();
    for (int row = 0; row < m_headers->rowCount(); ++row) {
        const QString name = text(m_headers, row, 0);
        if (!name.isEmpty())
            d.headers.emplace_back(name, text(m_headers, row, 1));
    }
    m_bodyEditor->storeInto(d);
}

bool ApiManagerDialog::importFile(const QString &path, QString *error)
{
    m_importSummary.clear();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    const QByteArray content = file.readAll();
    if (Api::isForeignApiFile(content))
        return applyImport(Api::importData(content), error);
    QString why;
    const std::vector<ApiNode> imported = ApiStore::importFrom(path, nodes(), &why);
    if (imported.empty()) {
        if (error)
            *error = why.isEmpty() ? tr("The file holds no APIs.") : why;
        return false;
    }
    QTreeWidgetItem *last = nullptr;
    for (const ApiNode &node : imported)
        last = addItem(node, nullptr);
    m_tree->expandAll();
    m_tree->setCurrentItem(last);
    return true;
}

bool ApiManagerDialog::importProject(const QString &folder, QString *error)
{
    m_importSummary.clear();
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    const ApiImportResult result = Api::importProject(folder);
    QGuiApplication::restoreOverrideCursor();
    return applyImport(result, error);
}

bool ApiManagerDialog::applyImport(const ApiImportResult &result, QString *error)
{
    m_importSummary.clear();
    {
        storeEditor();
        if (!result.error.isEmpty()) {
            if (error)
                *error = result.error;
            return false;
        }
        QTreeWidgetItem *last = nullptr;
        for (const ApiNode &node : result.nodes)
            last = addItem(node, nullptr);
        // Secret values of the authentication: stored with OK, like typed ones.
        for (auto it = result.authSecrets.cbegin(); it != result.authSecrets.cend(); ++it)
            for (auto field = it->cbegin(); field != it->cend(); ++field)
                m_pendingSecrets[it.key()].insert(field.key(), field.value());
        QStringList lines;
        if (!result.nodes.empty())
            lines << tr("%1: %n request(s) imported.", nullptr, result.requestCount()).arg(result.kind);
        if (!result.environments.empty()) {
            QString why;
            if (m_importEnvironments && m_importEnvironments(result.environments, result.environmentSecrets, &why))
                lines << tr("%n environment(s) added (API → Environment).", nullptr, int(result.environments.size()));
            else
                lines << tr("The environments could not be added: %1").arg(why.isEmpty() ? tr("not available here") : why);
        }
        if (!result.warnings.isEmpty()) {
            QStringList notes = result.warnings.mid(0, 15);
            if (result.warnings.size() > 15)
                notes << tr("... and %n more.", nullptr, int(result.warnings.size() - 15));
            lines << QString() << tr("Notes:") << notes;
        }
        m_importSummary = lines.join(QLatin1Char('\n'));
        if (last) {
            m_tree->expandAll();
            m_tree->setCurrentItem(last);
        }
        return true;
    }
}

bool ApiManagerDialog::exportFile(const QString &path, QString *error)
{
    storeEditor();
    QTreeWidgetItem *current = m_tree->currentItem();
    if (!current) {
        if (error)
            *error = tr("Select the entry to export.");
        return false;
    }
    return ApiStore::exportTo(path, nodeOf(current), error);
}

void ApiManagerDialog::accept()
{
    const std::vector<ApiNode> roots = nodes();
    // The first problem is shown and its entry selected; the dialog stays open.
    std::function<bool(QTreeWidgetItem *)> check = [&](QTreeWidgetItem *item) {
        QStringList problems;
        if (item->data(0, kGroupRole).toBool()) {
            if (item->text(0).trimmed().isEmpty())
                problems << tr("The group needs a name.");
            if (const ApiVariablesEditor *editor = m_groupEditors.value(item->data(0, kIdRole).toString()))
                problems << Api::validateVariables(editor->variables());
            problems << Api::validateAuth(m_groupAuths.value(item->data(0, kIdRole).toString()));
        } else {
            ApiDefinition d = m_requests.value(item->data(0, kIdRole).toString());
            d.name = item->text(0);
            problems = Api::validate(d) + Api::validateAuth(d.auth) + Api::validateExtracts(d.extracts);
        }
        if (!problems.isEmpty()) {
            m_tree->setCurrentItem(item);
            m_problems->setText(problems.join(QLatin1Char('\n')));
            return false;
        }
        for (int i = 0; i < item->childCount(); ++i)
            if (!check(item->child(i)))
                return false;
        return true;
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        if (!check(m_tree->topLevelItem(i)))
            return;
    QString error;
    // Secret values first: the files refer to them.
    // Authentication: typed values are written, values no longer used are removed, and
    // so is everything of deleted entries (their stored secrets and OAuth2 tokens).
    QHash<QString, ApiAuth> finalAuths;
    QHash<QString, ApiConnection> finalConnections;
    std::function<void(const ApiNode &)> collect = [&](const ApiNode &node) {
        finalAuths.insert(node.id(), node.api.auth);
        finalConnections.insert(node.id(), node.api.connection);
        for (const ApiNode &child : node.children)
            collect(child);
    };
    for (const ApiNode &root : roots)
        collect(root);
    QHash<QString, SecretChanges> authChanges;
    QStringList goneOwners;
    for (auto it = m_pendingSecrets.cbegin(); it != m_pendingSecrets.cend(); ++it) {
        const auto final = finalAuths.constFind(it.key());
        if (final == finalAuths.cend())
            continue;
        for (auto value = it->cbegin(); value != it->cend(); ++value)
            if (final->usedSecrets().contains(value.key()))
                authChanges[it.key()].write.insert(value.key(), value.value());
    }
    for (auto it = m_originalAuthSecrets.cbegin(); it != m_originalAuthSecrets.cend(); ++it) {
        const auto final = finalAuths.constFind(it.key());
        if (final == finalAuths.cend()) {
            goneOwners << it.key();
            continue;
        }
        for (const QString &field : *it)
            if (!final->storedSecrets.contains(field))
                authChanges[it.key()].remove << field;
    }
    // Client certificate passwords: typed ones written, unused ones removed.
    QHash<QString, QString> tlsWrites;
    QStringList tlsRemoves;
    for (auto it = m_pendingTlsPasswords.cbegin(); it != m_pendingTlsPasswords.cend(); ++it)
        if (finalConnections.value(it.key()).passwordStored)
            tlsWrites.insert(it.key(), it.value());
    for (const QString &id : std::as_const(m_originalTlsPasswords))
        if (!finalConnections.value(id).passwordStored)
            tlsRemoves << id;
    bool secretsChange = !m_removedWithSecrets.isEmpty() || !authChanges.isEmpty() || !goneOwners.isEmpty()
                         || !tlsWrites.isEmpty() || !tlsRemoves.isEmpty();
    for (const ApiVariablesEditor *editor : std::as_const(m_groupEditors))
        secretsChange = secretsChange || !editor->secretChanges().isEmpty();
    if (secretsChange) {
        SecretStore *secrets = m_secrets ? m_secrets->open(this) : nullptr;
        if (!secrets) {
            m_problems->setText(tr("The secret values could not be stored: %1")
                                    .arg(m_secrets ? m_secrets->lastError() : tr("no secret storage")));
            return;
        }
        bool ok = true;
        for (const QString &id : std::as_const(m_removedWithSecrets))
            ok = ok && Api::removeSecretScope(secrets, Api::groupSecretPrefix(id), &error);
        for (auto it = m_groupEditors.cbegin(); it != m_groupEditors.cend() && ok; ++it)
            ok = Api::applySecretChanges(secrets, Api::groupSecretPrefix(it.key()), it.value()->secretChanges(), &error);
        for (auto it = authChanges.cbegin(); it != authChanges.cend() && ok; ++it)
            ok = Api::applySecretChanges(secrets, Api::authSecretPrefix(it.key()), it.value(), &error);
        for (const QString &owner : std::as_const(goneOwners)) {
            ok = ok && Api::removeSecretScope(secrets, Api::authSecretPrefix(owner), &error);
            ApiOAuth::forget(owner, secrets);
        }
        for (auto it = tlsWrites.cbegin(); it != tlsWrites.cend() && ok; ++it)
            ok = secrets->write(Api::clientPasswordKey(it.key()), it.value());
        for (const QString &id : std::as_const(tlsRemoves))
            ok = ok && secrets->remove(Api::clientPasswordKey(id));
        if (!ok && error.isEmpty())
            error = secrets->lastError();
        if (!ok) {
            m_problems->setText(tr("The secret values could not be stored: %1").arg(error));
            return;
        }
    }
    if (!m_store->save(roots, &error)) {
        m_problems->setText(tr("The APIs could not be saved: %1").arg(error));
        return;
    }
    QDialog::accept();
}

} // namespace wplus
