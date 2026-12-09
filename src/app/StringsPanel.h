#pragma once

#include "core/ExecutableMap.h"
#include "core/StringScan.h"

#include <QAbstractTableModel>
#include <QPointer>
#include <QWidget>

#include <atomic>
#include <memory>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QSortFilterProxyModel;
class QSpinBox;
class QTreeView;

namespace wplus {

class EditorView;

// The strings found in a file, with their offsets and (in program files) addresses.
class StringsModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column { Offset, Address, Type, Text, ColumnCount };

    using QAbstractTableModel::QAbstractTableModel;

    void clear(std::optional<ExecutableMap> map);
    void append(QList<FoundString> &&strings);
    const FoundString &at(int row) const { return m_strings[size_t(row)]; }

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
    std::vector<FoundString> m_strings;
    std::optional<ExecutableMap> m_map;
};

// View → Strings: the readable strings of the current document, like `strings` or
// FLOSS: ASCII and UTF-16 with a minimum length, offset and section; a double-click (or
// Enter) selects the string, so the hex view goes there. Made when first shown; scans on a
// worker thread when it gets a view, the options change or Refresh is clicked, never on edits.
class StringsPanel : public QWidget
{
    Q_OBJECT

public:
    explicit StringsPanel(QWidget *parent = nullptr);
    ~StringsPanel() override;

    void setView(EditorView *view); // nullptr: empty, no work
    EditorView *view() const { return m_view; }
    void refresh();
    bool isScanning() const { return m_scanning; }

    StringsModel *model() const { return m_model; }
    QSortFilterProxyModel *proxy() const { return m_proxy; }
    QTreeView *list() const { return m_list; }
    QLabel *summary() const { return m_summary; }

signals:
    // A string was chosen: select these bytes.
    void jumpRequested(qint64 offset, qint64 length);

private:
    void cancel();
    void updateSummary();
    void activate(const QModelIndex &index);

    QSpinBox *m_minLength;
    QComboBox *m_kinds;
    QLineEdit *m_filter;
    QLabel *m_summary;
    QTreeView *m_list;
    StringsModel *m_model;
    QSortFilterProxyModel *m_proxy;
    QPointer<EditorView> m_view;
    std::shared_ptr<std::atomic_bool> m_cancelled;
    quint64 m_generation = 0;
    bool m_scanning = false;
    bool m_limited = false;
};

} // namespace wplus
