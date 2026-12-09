#include "ApiExtract.h"

#include "core/ValuePath.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QTableWidget>
#include <QVBoxLayout>

namespace wplus {

namespace {

class ExtractText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::ApiExtract)
};

QString sourceName(ApiExtract::Source source)
{
    switch (source) {
    case ApiExtract::Source::XPath:
        return ExtractText::tr("XPath");
    case ApiExtract::Source::Header:
        return ExtractText::tr("Response header");
    case ApiExtract::Source::Regex:
        return ExtractText::tr("Regular expression");
    case ApiExtract::Source::JsonPath:
        break;
    }
    return ExtractText::tr("JSONPath");
}

QString targetName(ApiExtract::Target target)
{
    switch (target) {
    case ApiExtract::Target::Environment:
        return ExtractText::tr("Active environment");
    case ApiExtract::Target::Global:
        return ExtractText::tr("All environments");
    case ApiExtract::Target::Session:
        break;
    }
    return ExtractText::tr("This session");
}

} // namespace

namespace Api {

QString extractValue(const ApiExtract &rule, const ApiResponse &response, bool *found, QString *error)
{
    *found = false;
    switch (rule.source) {
    case ApiExtract::Source::JsonPath:
        return JsonPath::selectText(response.body, rule.expression, found, error);
    case ApiExtract::Source::XPath: {
        const QStringList values = XPath::select(response.body, rule.expression, error);
        *found = !values.isEmpty();
        return values.value(0).trimmed();
    }
    case ApiExtract::Source::Header:
        for (const auto &[name, value] : response.headers) {
            if (name.compare(rule.expression.trimmed().toUtf8(), Qt::CaseInsensitive) == 0) {
                *found = true;
                return QString::fromUtf8(value);
            }
        }
        return {};
    case ApiExtract::Source::Regex: {
        const QRegularExpression pattern(rule.expression);
        if (!pattern.isValid()) {
            if (error)
                *error = ExtractText::tr("\"%1\" is no valid regular expression.").arg(rule.expression);
            return {};
        }
        // In the body (headers have their own source).
        const QRegularExpressionMatch match = pattern.match(QString::fromUtf8(response.body));
        if (!match.hasMatch())
            return {};
        *found = true;
        return match.lastCapturedIndex() >= 1 ? match.captured(1) : match.captured(0);
    }
    }
    return {};
}

std::vector<Extracted> extract(const std::vector<ApiExtract> &rules, const ApiResponse &response, const QDateTime &now,
                               QStringList *problems)
{
    std::vector<Extracted> values;
    for (const ApiExtract &rule : rules) {
        bool found = false;
        QString error;
        const QString value = extractValue(rule, response, &found, &error);
        if (!found) {
            if (problems)
                *problems << (error.isEmpty() ? ExtractText::tr("{{%1}}: \"%2\" found nothing in the answer.").arg(rule.variable, rule.expression)
                                              : QStringLiteral("{{%1}}: %2").arg(rule.variable, error));
            continue;
        }
        Extracted extracted{rule, value, {}};
        const QString lifetime = rule.lifetime.trimmed();
        if (!lifetime.isEmpty()) {
            bool number = false;
            qint64 seconds = lifetime.toLongLong(&number);
            if (!number && lifetime.startsWith(QLatin1Char('$'))) {
                bool hasLifetime = false;
                seconds = JsonPath::selectText(response.body, lifetime, &hasLifetime).toLongLong(&number);
                number = number && hasLifetime;
            }
            if (number && seconds > 0)
                extracted.expires = now.addSecs(seconds);
            else if (problems)
                *problems << ExtractText::tr("{{%1}}: no lifetime from \"%2\"; the value does not expire.").arg(rule.variable, lifetime);
        }
        values.push_back(extracted);
    }
    return values;
}

QStringList producedVariables(const ApiDefinition &definition)
{
    QStringList names;
    for (const ApiExtract &rule : definition.extracts)
        if (!names.contains(rule.variable))
            names << rule.variable;
    return names;
}

QStringList validateExtracts(const std::vector<ApiExtract> &rules)
{
    static const QRegularExpression identifier(QStringLiteral("^[A-Za-z_][A-Za-z0-9_.-]*$"));
    QStringList problems;
    for (const ApiExtract &rule : rules) {
        if (!identifier.match(rule.variable).hasMatch())
            problems << ExtractText::tr("\"%1\" is not a valid variable name (letters, digits, _ . -).").arg(rule.variable);
        if (rule.expression.trimmed().isEmpty())
            problems << ExtractText::tr("{{%1}}: the expression is missing.").arg(rule.variable);
        else if (rule.source == ApiExtract::Source::Regex && !QRegularExpression(rule.expression).isValid())
            problems << ExtractText::tr("\"%1\" is no valid regular expression.").arg(rule.expression);
        else if (rule.source == ApiExtract::Source::JsonPath && !rule.expression.trimmed().startsWith(QLatin1Char('$')))
            problems << ExtractText::tr("{{%1}}: a JSONPath starts with $ (e.g. $.access_token).").arg(rule.variable);
        else if (rule.source == ApiExtract::Source::XPath && !rule.expression.trimmed().startsWith(QLatin1Char('/')))
            problems << ExtractText::tr("{{%1}}: an XPath starts with / or // (e.g. //token).").arg(rule.variable);
        const QString lifetime = rule.lifetime.trimmed();
        bool number = false;
        lifetime.toLongLong(&number);
        if (!lifetime.isEmpty() && !number && !lifetime.startsWith(QLatin1Char('$')))
            problems << ExtractText::tr("{{%1}}: the lifetime is a number of seconds or a JSONPath such as $.expires_in.").arg(rule.variable);
    }
    return problems;
}

} // namespace Api

// ---------------------------------------------------------------- editor

ApiExtractEditor::ApiExtractEditor(QWidget *parent)
    : QWidget(parent)
    , m_table(new QTableWidget(0, 6, this))
    , m_needs(new QComboBox(this))
{
    m_table->setObjectName(QStringLiteral("apiExtracts"));
    m_needs->setObjectName(QStringLiteral("apiNeeds"));
    m_table->setHorizontalHeaderLabels({tr("From"), tr("Expression"), tr("Variable"), tr("Kept for"), tr("Secret"), tr("Lifetime")});
    m_table->horizontalHeader()->setSectionResizeMode(ExpressionColumn, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(SecretColumn, QHeaderView::ResizeToContents);
    m_table->verticalHeader()->hide();
    m_table->setToolTip(tr("Lifetime: seconds, or a JSONPath into the answer such as $.expires_in; empty: no limit"));
    auto *help = new QLabel(tr("Values of the answer go into {{variables}} for the requests after it, e.g. "
                               "$.access_token of a login into {{token}}."),
                            this);
    help->setWordWrap(true);
    auto *add = new QPushButton(tr("Add &Rule"), this);
    add->setObjectName(QStringLiteral("addExtract"));
    auto *remove = new QPushButton(tr("Remove Rule"), this);
    remove->setObjectName(QStringLiteral("removeExtract"));
    connect(add, &QPushButton::clicked, this, [this] { addRule(); });
    connect(remove, &QPushButton::clicked, this, [this] {
        if (m_table->currentRow() >= 0)
            m_table->removeRow(m_table->currentRow());
    });
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(add);
    buttons->addWidget(remove);
    buttons->addStretch();
    auto *needsForm = new QFormLayout;
    needsForm->addRow(tr("Run &first:"), m_needs);
    m_needs->setToolTip(tr("This request runs first when a variable it fills is missing or expired (e.g. a login)"));
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(help);
    layout->addWidget(m_table, 1);
    layout->addLayout(buttons);
    layout->addLayout(needsForm);
}

void ApiExtractEditor::setRequests(const std::vector<std::pair<QString, QString>> &requests)
{
    const QString current = m_needs->currentData().toString();
    m_needs->clear();
    m_needs->addItem(tr("(none)"), QString());
    for (const auto &[id, name] : requests)
        m_needs->addItem(name, id);
    m_needs->setCurrentIndex(std::max(0, m_needs->findData(current)));
}

int ApiExtractEditor::addRule(const ApiExtract &rule)
{
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    auto *source = new QComboBox(m_table);
    for (const auto s : {ApiExtract::Source::JsonPath, ApiExtract::Source::XPath, ApiExtract::Source::Header, ApiExtract::Source::Regex})
        source->addItem(sourceName(s), int(s));
    source->setCurrentIndex(source->findData(int(rule.source)));
    m_table->setCellWidget(row, SourceColumn, source);
    m_table->setItem(row, ExpressionColumn, new QTableWidgetItem(rule.expression));
    m_table->setItem(row, VariableColumn, new QTableWidgetItem(rule.variable));
    auto *target = new QComboBox(m_table);
    for (const auto t : {ApiExtract::Target::Session, ApiExtract::Target::Environment, ApiExtract::Target::Global})
        target->addItem(targetName(t), int(t));
    target->setCurrentIndex(target->findData(int(rule.target)));
    m_table->setCellWidget(row, TargetColumn, target);
    auto *secret = new QTableWidgetItem;
    secret->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
    secret->setCheckState(rule.secret ? Qt::Checked : Qt::Unchecked);
    m_table->setItem(row, SecretColumn, secret);
    m_table->setItem(row, LifetimeColumn, new QTableWidgetItem(rule.lifetime));
    return row;
}

void ApiExtractEditor::load(const ApiDefinition &d)
{
    m_table->setRowCount(0);
    for (const ApiExtract &rule : d.extracts)
        addRule(rule);
    m_needs->setCurrentIndex(std::max(0, m_needs->findData(d.needs)));
}

void ApiExtractEditor::storeInto(ApiDefinition &d) const
{
    d.extracts.clear();
    for (int row = 0; row < m_table->rowCount(); ++row) {
        ApiExtract rule;
        rule.source = ApiExtract::Source(qobject_cast<QComboBox *>(m_table->cellWidget(row, SourceColumn))->currentData().toInt());
        rule.expression = m_table->item(row, ExpressionColumn)->text().trimmed();
        rule.variable = m_table->item(row, VariableColumn)->text().trimmed();
        rule.target = ApiExtract::Target(qobject_cast<QComboBox *>(m_table->cellWidget(row, TargetColumn))->currentData().toInt());
        rule.secret = m_table->item(row, SecretColumn)->checkState() == Qt::Checked;
        rule.lifetime = m_table->item(row, LifetimeColumn)->text().trimmed();
        if (!rule.variable.isEmpty() || !rule.expression.isEmpty())
            d.extracts.push_back(rule);
    }
    d.needs = m_needs->currentData().toString();
}

} // namespace wplus
