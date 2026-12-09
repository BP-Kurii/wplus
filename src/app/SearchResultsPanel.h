#pragma once

#include "core/SearchJob.h"

#include <QDockWidget>
#include <QHash>

#include <vector>

class QLabel;
namespace wplus {
class DisplayFilterSet;
}
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace wplus {

// Dock panel listing search results grouped by file (or open document).
// Double-click or Enter on a result emits resultActivated().
class SearchResultsPanel : public QDockWidget
{
    Q_OBJECT

public:
    explicit SearchResultsPanel(QWidget *parent = nullptr);

    void begin(const QString &title); // clears the list and shows the panel
    void addResults(const QList<SearchResult> &results);
    void setProgress(const QString &text);
    void finish(const QString &summary);
    int resultCount() const { return int(m_results.size()); }
    QTreeWidget *tree() const { return m_tree; }
    // Results of open documents follow later edits: offsets and line numbers move,
    // and results whose text was changed become stale (greyed, cannot be opened).
    void documentEdited(quintptr tag, qint64 position, qint64 removedLength, qint64 insertedLength, qint64 lineDelta);
    void documentReplaced(quintptr tag); // reloaded, or closed: all its results become stale
    bool isStale(int index) const { return m_stale[size_t(index)]; }
    const SearchResult &result(int index) const { return m_results[size_t(index)]; }
    // Result lines are shown masked by these filters (e.g. hidden passwords).
    void setDisplayFilters(const DisplayFilterSet *filters) { m_filters = filters; }

signals:
    void resultActivated(const wplus::SearchResult &result);
    void cancelRequested();

private:
    QTreeWidgetItem *groupFor(const SearchResult &result);
    void updateItem(int index);
    void markStale(int index);
    void activate(QTreeWidgetItem *item);

    QTreeWidget *m_tree;
    QLabel *m_summary;
    QToolButton *m_cancel;
    const DisplayFilterSet *m_filters = nullptr;
    QHash<QString, QTreeWidgetItem *> m_groups;
    std::vector<SearchResult> m_results;
    std::vector<QTreeWidgetItem *> m_items; // the list entry of each result
    std::vector<QString> m_texts;           // the shown line text of each result (after "Line n: ")
    std::vector<qsizetype> m_textMatch;     // where the match starts in m_texts
    std::vector<bool> m_stale;
};

} // namespace wplus
