#pragma once

#include "core/ValueSearch.h"

#include <QPointer>
#include <QWidget>

#include <atomic>
#include <memory>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace wplus {

class EditorView;

// Search → Find Values, a dock like 010 Editor's: numbers in the bytes (integers of
// 1-8 bytes, floats; one value, a range or a comparison; either byte order; aligned or not), or
// a structure path (XPath/JSONPath) over the parts of the file's binary format and its applied
// structures. Runs on a worker thread; a double-click (Enter) selects the bytes found.
class ValueSearchPanel : public QWidget
{
    Q_OBJECT

public:
    explicit ValueSearchPanel(QWidget *parent = nullptr);
    ~ValueSearchPanel() override;

    void setView(EditorView *view); // the document searched; nullptr: none
    EditorView *view() const { return m_view; }

    enum class Mode { Value, Path };
    void setMode(Mode mode);
    // Starts a search with what the fields hold; results follow (finished()).
    void search();
    bool isSearching() const { return m_searching; }
    QTreeWidget *results() const { return m_results; }
    QLabel *summary() const { return m_summary; }
    QLineEdit *valueEdit() const { return m_value; }
    QLineEdit *pathEdit() const { return m_path; }

    static constexpr int kMaxShown = 10000;

signals:
    void jumpRequested(qint64 offset, qint64 length);
    void finished();

private:
    void cancel();
    void activate(QTreeWidgetItem *item);
    ValueSearch::Query queryFromFields() const;

    QPointer<EditorView> m_view;
    QComboBox *m_mode;
    QStackedWidget *m_pages;
    QLineEdit *m_value;
    QComboBox *m_kind;
    QComboBox *m_size;
    QComboBox *m_order;
    QCheckBox *m_aligned;
    QCheckBox *m_selectionOnly;
    QLineEdit *m_path;
    QPushButton *m_find;
    QLabel *m_summary;
    QTreeWidget *m_results;
    std::shared_ptr<std::atomic_bool> m_cancel;
    quint64 m_generation = 0;
    bool m_searching = false;
};

} // namespace wplus
