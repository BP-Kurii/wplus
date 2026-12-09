#pragma once

#include "ApiCall.h"

#include <QDialog>
#include <QString>

#include <vector>

class QTreeWidget;

namespace wplus {

// The history of API calls: the last kMaxCalls calls per API, newest
// first, in <data>/api-history/<api id>.json. Secrets are placeholders (ApiCall), bodies
// longer than kMaxBodyBytes keep only their start.
class ApiHistory
{
public:
    explicit ApiHistory(QString folder);

    void add(const ApiCall &call);
    std::vector<ApiCall> calls(const QString &apiId) const;
    void clear(const QString &apiId);
    QString fileOf(const QString &apiId) const;

    static constexpr int kMaxCalls = 20;
    static constexpr qint64 kMaxBodyBytes = 1024 * 1024;

private:
    QString m_folder;
};

// API -> History: the earlier calls of the current call document's API (time, status,
// parameters, duration); open one, or compare it with the current call.
class ApiHistoryDialog : public QDialog
{
    Q_OBJECT

public:
    ApiHistoryDialog(const QString &apiName, std::vector<ApiCall> calls, QWidget *parent = nullptr);
    QTreeWidget *list() const { return m_list; }
    const std::vector<ApiCall> &calls() const { return m_calls; }

signals:
    void openRequested(const wplus::ApiCall &call);
    void compareRequested(const wplus::ApiCall &call);

private:
    const ApiCall *selected() const;

    std::vector<ApiCall> m_calls;
    QTreeWidget *m_list;
};

} // namespace wplus
