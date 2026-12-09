#include "FormatCommandDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <QVBoxLayout>

namespace wplus {

FormatCommandDialog::FormatCommandDialog(const FormatCommandForm &form, Preview preview, QWidget *parent)
    : QDialog(parent)
    , m_form(form)
    , m_preview(std::move(preview))
{
    setObjectName(QStringLiteral("formatCommandDialog"));
    setWindowTitle(form.title);
    auto *layout = new QVBoxLayout(this);
    auto *fields = new QFormLayout;
    layout->addLayout(fields);

    m_previewTimer.setSingleShot(true);
    m_previewTimer.setInterval(200);
    connect(&m_previewTimer, &QTimer::timeout, this, &FormatCommandDialog::updatePreview);
    const auto changed = [this] {
        if (m_previewView)
            m_previewTimer.start();
    };

    using Kind = FormatCommandField::Kind;
    for (const FormatCommandField &field : form.fields) {
        QWidget *editor = nullptr;
        switch (field.kind) {
        case Kind::Number: {
            auto *spin = new QSpinBox(this);
            spin->setRange(field.minimum, field.maximum);
            spin->setValue(field.value.toInt());
            connect(spin, &QSpinBox::valueChanged, this, changed);
            editor = spin;
            break;
        }
        case Kind::Check: {
            auto *check = new QCheckBox(field.label, this);
            check->setChecked(field.value == QLatin1String("1"));
            connect(check, &QCheckBox::toggled, this, changed);
            editor = check;
            break;
        }
        case Kind::Choice: {
            auto *combo = new QComboBox(this);
            for (qsizetype i = 0; i < field.choiceValues.size(); ++i)
                combo->addItem(i < field.choiceTexts.size() ? field.choiceTexts[i] : field.choiceValues[i], field.choiceValues[i]);
            combo->setCurrentIndex(std::max<int>(0, int(field.choiceValues.indexOf(field.value))));
            connect(combo, &QComboBox::currentIndexChanged, this, changed);
            editor = combo;
            break;
        }
        case Kind::Text: {
            auto *line = new QLineEdit(field.value, this);
            line->setMinimumWidth(360);
            connect(line, &QLineEdit::textChanged, this, changed);
            editor = line;
            break;
        }
        }
        editor->setObjectName(QStringLiteral("field:") + field.key);
        editor->setToolTip(field.toolTip);
        if (field.kind == Kind::Check)
            fields->addRow(QString(), editor);
        else
            fields->addRow(field.label, editor);
        m_editors.push_back(editor);
    }
    if (!form.help.isEmpty()) {
        auto *help = new QLabel(form.help, this);
        help->setWordWrap(true);
        help->setTextFormat(Qt::PlainText);
        help->setForegroundRole(QPalette::PlaceholderText);
        layout->addWidget(help);
    }
    if (form.preview && m_preview) {
        layout->addWidget(new QLabel(tr("Preview:"), this));
        m_previewView = new QPlainTextEdit(this);
        m_previewView->setObjectName(QStringLiteral("preview"));
        m_previewView->setReadOnly(true);
        m_previewView->setLineWrapMode(QPlainTextEdit::NoWrap);
        m_previewView->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        m_previewView->setMinimumSize(560, 200);
        layout->addWidget(m_previewView, 1);
        updatePreview();
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

QString FormatCommandDialog::value(const FormatCommandField &field) const
{
    const auto index = size_t(&field - m_form.fields.data());
    QWidget *editor = m_editors[index];
    if (auto *spin = qobject_cast<QSpinBox *>(editor))
        return QString::number(spin->value());
    if (auto *check = qobject_cast<QCheckBox *>(editor))
        return check->isChecked() ? QStringLiteral("1") : QStringLiteral("0");
    if (auto *combo = qobject_cast<QComboBox *>(editor))
        return combo->currentData().toString();
    if (auto *line = qobject_cast<QLineEdit *>(editor))
        return line->text().remove(QLatin1Char('\n')).remove(QLatin1Char('\r'));
    return {};
}

QString FormatCommandDialog::commandId() const
{
    QString id = m_form.variant;
    for (const FormatCommandField &field : m_form.fields)
        id += QLatin1Char('\n') + field.key + QLatin1Char('=') + value(field);
    return id;
}

void FormatCommandDialog::setValue(const QString &key, const QString &value)
{
    for (size_t index = 0; index < m_form.fields.size(); ++index) {
        if (m_form.fields[index].key != key)
            continue;
        QWidget *editor = m_editors[index];
        if (auto *spin = qobject_cast<QSpinBox *>(editor))
            spin->setValue(value.toInt());
        else if (auto *check = qobject_cast<QCheckBox *>(editor))
            check->setChecked(value == QLatin1String("1"));
        else if (auto *combo = qobject_cast<QComboBox *>(editor))
            combo->setCurrentIndex(std::max(0, combo->findData(value)));
        else if (auto *line = qobject_cast<QLineEdit *>(editor))
            line->setText(value);
    }
}

QString FormatCommandDialog::previewText()
{
    m_previewTimer.stop();
    updatePreview();
    return m_previewView ? m_previewView->toPlainText() : QString();
}

void FormatCommandDialog::updatePreview()
{
    if (!m_previewView)
        return;
    const std::optional<QString> result = m_preview(commandId());
    m_previewView->setPlainText(result ? *result : tr("(No result: check the pattern.)"));
}

} // namespace wplus
