#pragma once

#include "core/LogScan.h"

#include <QPointer>
#include <QTabWidget>
#include <QWidget>

class QCheckBox;
class QLabel;
class QSortFilterProxyModel;
class QToolButton;
class QTreeView;

namespace wplus {

class DisplayFilterSet;
class EditorView;
class LogFilterPanel;
class LogGroupModel;
class LogScanRunner;

// View > Log Statistics: the groups of LogStatistics as a sortable list (level, count,
// pattern, first and last occurrence), most frequent first; by default only errors and
// warnings. A double click goes to the first occurrence; "Show All Occurrences" lists the
// group's entries in the log filter. Continues with appended data (follow mode).
class LogStatsPanel : public QWidget
{
    Q_OBJECT

public:
    LogStatsPanel(EditorView *view, const DisplayFilterSet *filters, QWidget *parent = nullptr);
    ~LogStatsPanel() override;

    EditorView *view() const { return m_view; }
    void setEntryRules(const QStringList &rules);
    void setVariableParts(const QStringList &parts); // AppSettingsValues::logVariableParts
    bool severeOnly() const;
    void setSevereOnly(bool on);
    // For tests: the groups shown (in the list's order) and whether the scan is done.
    int rowCount() const;
    QString patternAt(int row) const;
    qint64 countAt(int row) const;
    bool isScanning() const;
    void showOccurrencesOf(int row); // the row in the list's order

signals:
    void jumpRequested(qint64 offset);
    void occurrencesRequested(const QString &pattern, const std::vector<LogHit> &hits, bool complete);
    void closeRequested();
    void optionsChanged();

private:
    void refresh();
    int groupAt(int row) const;
    void contextMenu(const QPoint &position);

    QPointer<EditorView> m_view;
    const DisplayFilterSet *m_filters;
    LogScanRunner *m_runner;
    LogGroupModel *m_model;
    QSortFilterProxyModel *m_proxy;
    QCheckBox *m_severe;
    QLabel *m_status;
    QToolButton *m_occurrences;
    QTreeView *m_list;
};

// The part below the editor that holds the log filter and the log statistics as tabs
// (DocumentPage::setBottomPanel); gone when both are closed.
class LogPanels : public QTabWidget
{
    Q_OBJECT

public:
    LogPanels(EditorView *view, const DisplayFilterSet *filters, QWidget *parent = nullptr);

    LogFilterPanel *filter() const { return m_filter; }
    LogStatsPanel *statistics() const { return m_statistics; }
    LogFilterPanel *ensureFilter();
    LogStatsPanel *ensureStatistics();
    void closeFilter();
    void closeStatistics();
    void setRules(const QStringList &entryRules, const QStringList &variableParts);

signals:
    void jumpRequested(qint64 offset);
    void emptied();  // both closed: the window removes this part
    void changed();  // shown parts or their options (the session)

private:
    QPointer<EditorView> m_view;
    const DisplayFilterSet *m_filters;
    QPointer<LogFilterPanel> m_filter;
    QPointer<LogStatsPanel> m_statistics;
    QStringList m_entryRules;
    QStringList m_variableParts;
};

} // namespace wplus
