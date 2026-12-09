#include "ApiBodyEditor.h"

#include <QComboBox>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace wplus {

namespace {

QString cellText(const QTableWidget *table, int row, int column)
{
    const QTableWidgetItem *item = table->item(row, column);
    return item ? item->text() : QString();
}

QPushButton *button(const QString &text, const char *name, QWidget *parent)
{
    auto *b = new QPushButton(text, parent);
    b->setObjectName(QString::fromLatin1(name));
    return b;
}

} // namespace

ApiBodyEditor::ApiBodyEditor(QWidget *parent)
    : QWidget(parent)
    , m_kind(new QComboBox(this))
    , m_stack(new QStackedWidget(this))
    , m_contentType(new QComboBox(this))
    , m_body(new QPlainTextEdit(this))
    , m_form(new QTableWidget(0, 2, this))
    , m_multipart(new QTableWidget(0, 4, this))
    , m_file(new QLineEdit(this))
    , m_fileType(new QLineEdit(this))
{
    m_kind->setObjectName(QStringLiteral("apiBodyKind"));
    m_contentType->setObjectName(QStringLiteral("apiContentType"));
    m_body->setObjectName(QStringLiteral("apiBody"));
    m_form->setObjectName(QStringLiteral("apiFormFields"));
    m_multipart->setObjectName(QStringLiteral("apiMultipartFields"));
    m_file->setObjectName(QStringLiteral("apiBodyFile"));
    m_fileType->setObjectName(QStringLiteral("apiBodyFileType"));
    m_kind->addItem(tr("Text (JSON, XML, ...)"), int(ApiDefinition::BodyKind::Raw));
    m_kind->addItem(tr("Form (URL-encoded)"), int(ApiDefinition::BodyKind::Form));
    m_kind->addItem(tr("Multipart form (fields and files)"), int(ApiDefinition::BodyKind::Multipart));
    m_kind->addItem(tr("File (sent as it is)"), int(ApiDefinition::BodyKind::Binary));

    // Raw text.
    m_contentType->setEditable(true);
    m_contentType->addItems({QStringLiteral("application/json"), QStringLiteral("application/xml"), QStringLiteral("text/plain"),
                             QStringLiteral("application/x-www-form-urlencoded"), QStringLiteral("text/csv")});
    m_body->setPlaceholderText(QStringLiteral("{\"name\": \"{name}\"}"));
    m_body->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    auto *rawPage = new QWidget(this);
    auto *rawLayout = new QFormLayout(rawPage);
    rawLayout->setContentsMargins(0, 0, 0, 0);
    rawLayout->addRow(tr("Content-&Type:"), m_contentType);
    rawLayout->addRow(m_body);

    // Form.
    m_form->setHorizontalHeaderLabels({tr("Name"), tr("Value")});
    m_form->horizontalHeader()->setStretchLastSection(true);
    m_form->verticalHeader()->hide();
    auto *formPage = new QWidget(this);
    auto *formLayout = new QVBoxLayout(formPage);
    formLayout->setContentsMargins(0, 0, 0, 0);
    formLayout->addWidget(m_form, 1);
    auto *formButtons = new QHBoxLayout;
    QPushButton *addForm = button(tr("Add &Field"), "addFormField", this);
    QPushButton *removeForm = button(tr("Remove Field"), "removeFormField", this);
    formButtons->addWidget(addForm);
    formButtons->addWidget(removeForm);
    formButtons->addStretch();
    formLayout->addLayout(formButtons);
    connect(addForm, &QPushButton::clicked, this, [this] { addFormField(); });
    connect(removeForm, &QPushButton::clicked, this, [this] {
        if (m_form->currentRow() >= 0)
            m_form->removeRow(m_form->currentRow());
    });

    // Multipart.
    m_multipart->setHorizontalHeaderLabels({tr("Name"), tr("Value or file"), tr("File"), tr("Content type")});
    m_multipart->horizontalHeader()->setSectionResizeMode(ValueColumn, QHeaderView::Stretch);
    m_multipart->horizontalHeader()->setSectionResizeMode(FileColumn, QHeaderView::ResizeToContents);
    m_multipart->verticalHeader()->hide();
    auto *multipartPage = new QWidget(this);
    auto *multipartLayout = new QVBoxLayout(multipartPage);
    multipartLayout->setContentsMargins(0, 0, 0, 0);
    multipartLayout->addWidget(m_multipart, 1);
    auto *multipartButtons = new QHBoxLayout;
    QPushButton *addText = button(tr("Add Te&xt Field"), "addMultipartText", this);
    QPushButton *addFile = button(tr("Add F&ile..."), "addMultipartFile", this);
    QPushButton *removePart = button(tr("Remove Field"), "removeMultipartField", this);
    multipartButtons->addWidget(addText);
    multipartButtons->addWidget(addFile);
    multipartButtons->addWidget(removePart);
    multipartButtons->addStretch();
    multipartLayout->addLayout(multipartButtons);
    connect(addText, &QPushButton::clicked, this, [this] { addMultipartField({}); });
    connect(addFile, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Add File"));
        if (!path.isEmpty())
            addMultipartField({QStringLiteral("file"), path, true, {}});
    });
    connect(removePart, &QPushButton::clicked, this, [this] {
        if (m_multipart->currentRow() >= 0)
            m_multipart->removeRow(m_multipart->currentRow());
    });

    // A file.
    auto *filePage = new QWidget(this);
    auto *fileForm = new QFormLayout(filePage);
    fileForm->setContentsMargins(0, 0, 0, 0);
    auto *fileRow = new QHBoxLayout;
    QPushButton *browse = button(tr("&Browse..."), "browseBodyFile", this);
    fileRow->addWidget(m_file, 1);
    fileRow->addWidget(browse);
    // A layout as field: the label needs the edit as buddy for its shortcut.
    auto *fileLabel = new QLabel(tr("Fi&le:"), filePage);
    fileLabel->setBuddy(m_file);
    fileForm->addRow(fileLabel, fileRow);
    fileForm->addRow(tr("Content-T&ype:"), m_fileType);
    m_fileType->setPlaceholderText(tr("(guessed from the file)"));
    auto *fileNote = new QLabel(tr("The file is read when the request is sent (at most %1 MB). The path may hold "
                                   "{parameters} and {{variables}}.")
                                    .arg(Api::kMaxBodyFileBytes / (1024 * 1024)),
                                filePage);
    fileNote->setWordWrap(true);
    fileForm->addRow(fileNote);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Body File"), m_file->text());
        if (!path.isEmpty())
            m_file->setText(path);
    });

    m_stack->addWidget(rawPage);
    m_stack->addWidget(formPage);
    m_stack->addWidget(multipartPage);
    m_stack->addWidget(filePage);
    auto *kindRow = new QFormLayout;
    kindRow->addRow(tr("&Kind:"), m_kind);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(kindRow);
    layout->addWidget(m_stack, 1);
    connect(m_kind, &QComboBox::currentIndexChanged, m_stack, &QStackedWidget::setCurrentIndex);
}

int ApiBodyEditor::addFormField(const QString &name, const QString &value)
{
    const int row = m_form->rowCount();
    m_form->insertRow(row);
    m_form->setItem(row, NameColumn, new QTableWidgetItem(name));
    m_form->setItem(row, ValueColumn, new QTableWidgetItem(value));
    return row;
}

int ApiBodyEditor::addMultipartField(const ApiFormField &field)
{
    const int row = m_multipart->rowCount();
    m_multipart->insertRow(row);
    m_multipart->setItem(row, NameColumn, new QTableWidgetItem(field.name));
    m_multipart->setItem(row, ValueColumn, new QTableWidgetItem(field.value));
    auto *file = new QTableWidgetItem;
    file->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
    file->setCheckState(field.file ? Qt::Checked : Qt::Unchecked);
    file->setToolTip(tr("Checked: the value is the path of a file whose content is sent"));
    m_multipart->setItem(row, FileColumn, file);
    m_multipart->setItem(row, TypeColumn, new QTableWidgetItem(field.contentType));
    return row;
}

void ApiBodyEditor::load(const ApiDefinition &d)
{
    m_kind->setCurrentIndex(m_kind->findData(int(d.bodyKind)));
    m_stack->setCurrentIndex(m_kind->currentIndex());
    m_contentType->setCurrentText(d.bodyKind == ApiDefinition::BodyKind::Binary ? QStringLiteral("application/json") : d.contentType);
    m_body->setPlainText(d.body);
    m_form->setRowCount(0);
    m_multipart->setRowCount(0);
    for (const ApiFormField &f : d.formFields) {
        if (d.bodyKind == ApiDefinition::BodyKind::Form)
            addFormField(f.name, f.value);
        else
            addMultipartField(f);
    }
    m_file->setText(d.bodyFile);
    m_fileType->setText(d.bodyKind == ApiDefinition::BodyKind::Binary ? d.contentType : QString());
}

void ApiBodyEditor::storeInto(ApiDefinition &d) const
{
    d.bodyKind = ApiDefinition::BodyKind(m_kind->currentData().toInt());
    d.body = m_body->toPlainText();
    d.contentType = d.bodyKind == ApiDefinition::BodyKind::Binary ? m_fileType->text().trimmed() : m_contentType->currentText().trimmed();
    d.formFields.clear();
    // Only the fields of the chosen kind are kept.
    if (d.bodyKind == ApiDefinition::BodyKind::Form) {
        for (int row = 0; row < m_form->rowCount(); ++row) {
            const QString name = cellText(m_form, row, NameColumn).trimmed();
            if (!name.isEmpty())
                d.formFields.push_back({name, cellText(m_form, row, ValueColumn), false, {}});
        }
    } else if (d.bodyKind == ApiDefinition::BodyKind::Multipart) {
        for (int row = 0; row < m_multipart->rowCount(); ++row) {
            const QString name = cellText(m_multipart, row, NameColumn).trimmed();
            if (name.isEmpty())
                continue;
            const QTableWidgetItem *file = m_multipart->item(row, FileColumn);
            d.formFields.push_back({name, cellText(m_multipart, row, ValueColumn), file && file->checkState() == Qt::Checked,
                                    cellText(m_multipart, row, TypeColumn).trimmed()});
        }
    }
    d.bodyFile = d.bodyKind == ApiDefinition::BodyKind::Binary ? m_file->text().trimmed() : QString();
}

} // namespace wplus
