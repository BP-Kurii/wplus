#pragma once

#include "core/FolderCompare.h"

#include <QAbstractItemModel>
#include <QIcon>
#include <QPointer>
#include <QWidget>

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <thread>

class QCheckBox;
class QMimeData;
class QLabel;
class QLineEdit;
class QToolButton;
class QTreeView;

namespace wplus {

class ProgressCenter;
class ProgressTask;

// The tree of a folder comparison: name, status, both sides' size and date. Rows can
// be hidden by status (identical, different, only left, only right); a folder stays while
// something in it is shown.
class FolderCompareModel : public QAbstractItemModel
{
    Q_OBJECT

public:
    enum Column { Name, Status, Left, Right, ColumnCount };
    enum Filter { ShowSame, ShowDifferent, ShowLeftOnly, ShowRightOnly, FilterCount };

    explicit FolderCompareModel(QObject *parent = nullptr);

    void setComparison(std::shared_ptr<const FolderComparison> comparison);
    const FolderComparison *comparison() const { return m_comparison.get(); }
    void setShown(Filter filter, bool shown);
    bool isShown(Filter filter) const { return m_shown[size_t(filter)]; }
    // The entry of a row (FolderComparison::entries), -1 for none.
    int entryOf(const QModelIndex &index) const;
    QModelIndex indexOf(int entry, int column = 0) const;

    QModelIndex index(int row, int column, const QModelIndex &parent = {}) const override;
    QModelIndex parent(const QModelIndex &child) const override;
    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    QString statusText(int entry) const;

private:
    bool statusShown(FolderEntry::Status status) const;
    void rebuild();
    bool filter(int entry); // fills m_visible below `entry`; true when the entry itself is shown

    std::shared_ptr<const FolderComparison> m_comparison;
    std::array<bool, FilterCount> m_shown{true, true, true, true};
    std::vector<std::vector<int>> m_visible; // per entry: its shown children
    std::vector<int> m_row;                  // per entry: its row below its parent
    QIcon m_folderIcon;
    QIcon m_fileIcon;
};

// View > Folder Comparison: a dock at the bottom that compares two folders like
// WinMerge. The folders are typed, chosen, or dropped (two at once, or one on a side); the
// comparison runs on a worker thread. Double-click: a file on both sides opens as a compare
// tab, a file on one side as a document. Made only when first used (start time).
class FolderComparePanel : public QWidget
{
    Q_OBJECT

public:
    explicit FolderComparePanel(QWidget *parent = nullptr);
    ~FolderComparePanel() override;

    void setFolders(const QString &left, const QString &right);
    QString leftFolder() const;
    QString rightFolder() const;
    void setSkipFolders(const QStringList &patterns) { m_skipFolders = patterns; }
    void setProgressCenter(ProgressCenter *progress) { m_progress = progress; }
    void compare(); // the two folders again (a running comparison is cancelled)
    // Copying between the sides: the selected entries (files, or folders with what is in
    // them) to the other side, after a question; then the folders are compared again.
    void copySelection(FolderSide from);
    void copyEntries(const std::vector<int> &entries, FolderSide from); // no question
    std::vector<int> selectedEntries() const;
    const FolderCopyResult &lastCopy() const { return m_lastCopy; }
    void swapSides();
    bool isRunning() const { return m_running; }
    // One dropped folder: the empty side, else the right; two: both. Compares when both are set.
    void dropFolders(const QStringList &folders);
    void focusFolders(); // the first empty folder field
    static QStringList droppedFolders(const QMimeData *data); // local folders of a drop

    QTreeView *tree() const { return m_tree; }
    FolderCompareModel *model() const { return m_model; }
    QToolButton *filterButton(FolderCompareModel::Filter filter) const { return m_filters[size_t(filter)]; }
    QToolButton *copyButton(FolderSide from) const { return from == FolderSide::Left ? m_copyRight : m_copyLeft; }

signals:
    void compareRequested(const QString &left, const QString &right);
    void openRequested(const QStringList &files);
    void finished(); // a comparison is shown
    void filesWritten(const QStringList &files); // copied over (the window checks open documents)

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void stop();
    void run(std::function<void(const std::atomic_bool &, const FolderCompareProgress &)> first);
    void updateCopyButtons();
    void accept(std::shared_ptr<const FolderComparison> result, quint64 generation);
    void activate(const QModelIndex &index);
    void showContextMenu(const QPoint &pos);
    void updateSummary();
    void expandDifferences();
    QString chooseFolder(const QString &start);

    QLineEdit *m_left;
    QLineEdit *m_right;
    QCheckBox *m_contents;
    std::array<QToolButton *, FolderCompareModel::FilterCount> m_filters{};
    QToolButton *m_copyRight = nullptr; // left -> right
    QToolButton *m_copyLeft = nullptr;  // right -> left
    QLabel *m_summary;
    FolderCopyResult m_lastCopy;
    QTreeView *m_tree;
    FolderCompareModel *m_model;
    QStringList m_skipFolders;
    ProgressCenter *m_progress = nullptr;
    QPointer<ProgressTask> m_task;
    std::thread m_thread;
    std::shared_ptr<std::atomic_bool> m_cancel;
    quint64 m_generation = 0;
    bool m_running = false;
};

} // namespace wplus
