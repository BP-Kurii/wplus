#pragma once

#include "ApiClient.h"
#include "ApiDefinitions.h"

#include <QWidget>

class QComboBox;
class QTableWidget;

namespace wplus {

namespace Api {

// One value taken from an answer.
struct Extracted
{
    ApiExtract rule;
    QString value;
    QDateTime expires; // invalid: no limit
};

// The value of one rule; `found` false when the answer has none (or `error` for a bad rule).
QString extractValue(const ApiExtract &rule, const ApiResponse &response, bool *found, QString *error = nullptr);
// All rules of a request on its answer; rules that find nothing are named in `problems`.
std::vector<Extracted> extract(const std::vector<ApiExtract> &rules, const ApiResponse &response, const QDateTime &now,
                               QStringList *problems = nullptr);
// The variables a request fills.
QStringList producedVariables(const ApiDefinition &definition);
// Problems of the rules (empty name or expression, bad regular expression or lifetime).
QStringList validateExtracts(const std::vector<ApiExtract> &rules);

} // namespace Api

// The "Extract" tab of Manage APIs: which values of the answer go into which variables,
// and which request runs first when such a variable is missing or expired.
class ApiExtractEditor : public QWidget
{
    Q_OBJECT

public:
    enum Column { SourceColumn, ExpressionColumn, VariableColumn, TargetColumn, SecretColumn, LifetimeColumn };

    explicit ApiExtractEditor(QWidget *parent = nullptr);

    // The requests that can run first (id, name), without the one shown.
    void setRequests(const std::vector<std::pair<QString, QString>> &requests);
    void load(const ApiDefinition &definition);
    void storeInto(ApiDefinition &definition) const;

    QTableWidget *table() const { return m_table; }
    QComboBox *needsBox() const { return m_needs; }
    int addRule(const ApiExtract &rule = {});

private:
    QTableWidget *m_table;
    QComboBox *m_needs;
};

} // namespace wplus
