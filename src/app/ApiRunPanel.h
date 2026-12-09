#pragma once

#include "ApiCall.h"

#include <QDockWidget>

#include <optional>

#include <vector>

class QLabel;
class QPushButton;
class QTreeWidget;

namespace wplus {

// The results of running a whole API group, below the documents like the results of
// Find in Files: one row per request with its status, time, size and what went wrong; a double
// click opens the call as a document. Made when a group runs for the first time.
class ApiRunPanel : public QDockWidget
{
    Q_OBJECT

public:
    explicit ApiRunPanel(QWidget *parent = nullptr);

    // A new run: the list is emptied.
    void start(const QString &groupName, const QStringList &requestNames);
    // The result of request `index`: `call` is empty for a request that did not get as far as
    // sending (skipped, or a problem before it); `text` says why.
    void addResult(int index, bool ok, bool skipped, const QString &text, const std::optional<ApiCall> &call);
    void finish(bool stopped);

    int rowCount() const;
    QTreeWidget *list() const { return m_list; }
    QString summary() const; // the line above the list

signals:
    void openRequested(const wplus::ApiCall &call);
    void stopRequested();
    void runAgainRequested();

private:
    void updateSummary(bool running);

    QLabel *m_summary;
    QPushButton *m_stop;
    QPushButton *m_again;
    QTreeWidget *m_list;
    QString m_group;
    std::vector<std::optional<ApiCall>> m_calls;
    int m_ok = 0, m_failed = 0, m_skipped = 0, m_total = 0;
    qint64 m_elapsedMs = 0;
};

} // namespace wplus
