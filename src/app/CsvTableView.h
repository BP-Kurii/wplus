#pragma once

#include <QPointer>
#include <QWidget>

#include <atomic>
#include <memory>
#include <thread>

class QLabel;
class QLineEdit;
class QTableView;
class QTimer;

namespace wplus {

class CsvTableModel;
class CsvTableProxy;
class DisplayFilterSet;
class EditorView;

// View > Table View for CSV: the records as a table instead of the text. Sorting (a
// click on a column title) and the filter change only what is shown; the file keeps its order.
// A double click edits a cell (written back quoted as needed, one undo step); "Show in Text"
// goes to the record in the editor. The records are read on a worker thread (up to 256 MB) and
// again after changes.
class CsvTableView : public QWidget
{
    Q_OBJECT

public:
    CsvTableView(EditorView *view, const DisplayFilterSet *filters, QWidget *parent = nullptr);
    ~CsvTableView() override;

    EditorView *view() const { return m_view; }
    QTableView *table() const { return m_table; }
    void setFilterText(const QString &text);
    bool isLoading() const;
    int rowCount() const;       // shown (after the filter)
    int recordCount() const;    // all data records
    QString cell(int row, int column) const; // as shown (row after sorting and filtering)
    qint64 recordStart(int row) const;       // the shown row's offset in the document

    static constexpr qint64 kMaxBytes = 256LL * 1024 * 1024;

signals:
    void showInText(qint64 offset);

private:
    void reload();
    void updateStatus();

    QPointer<EditorView> m_view;
    CsvTableModel *m_model;
    CsvTableProxy *m_proxy;
    QTableView *m_table;
    QLineEdit *m_filter;
    QLabel *m_status;
    QTimer *m_reloadTimer;
    QTimer *m_filterTimer;
};

} // namespace wplus
