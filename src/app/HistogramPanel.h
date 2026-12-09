#pragma once

#include "core/Entropy.h"

#include <QPointer>
#include <QWidget>

#include <atomic>
#include <memory>

class QCheckBox;
class QLabel;
class QPushButton;
class QTreeWidget;

namespace wplus {

class EditorView;
class HistogramChart;

// View > Histogram: how often each byte value occurs in the document (or the
// selection), as bars and as a sortable table, with the entropy. Counted on a worker thread when
// it gets a view, an option changes or Refresh is clicked, never on edits. A double-click on a
// bar or row selects the next occurrence of that byte after the selection.
class HistogramPanel : public QWidget
{
    Q_OBJECT

public:
    explicit HistogramPanel(QWidget *parent = nullptr);
    ~HistogramPanel() override;

    void setView(EditorView *view); // nullptr: empty, no work
    EditorView *view() const { return m_view; }
    void refresh();
    bool isCounting() const { return m_counting; }
    const ByteHistogram &histogram() const { return m_histogram; }
    QTreeWidget *table() const { return m_table; }
    QLabel *summary() const { return m_summary; }
    HistogramChart *chart() const { return m_chart; }
    // Selects the next `byte` after the view's selection (from the start when none follows).
    void findNext(int byte);

signals:
    void jumpRequested(qint64 offset, qint64 length);
    void finished();

private:
    void cancel();
    void display(const ByteHistogram &histogram);
    void fillTable();

    QPointer<EditorView> m_view;
    QCheckBox *m_selectionOnly;
    QCheckBox *m_logarithmic;
    QCheckBox *m_hideZero;
    QPushButton *m_refresh;
    QLabel *m_summary;
    HistogramChart *m_chart;
    QTreeWidget *m_table;
    ByteHistogram m_histogram;
    std::shared_ptr<std::atomic_bool> m_cancel;
    quint64 m_generation = 0;
    bool m_counting = false;
};

} // namespace wplus
