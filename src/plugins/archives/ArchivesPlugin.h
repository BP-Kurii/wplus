#pragma once

#include "ArchiveExtract.h"

#include <wplus/PluginApi.h>

#include <QAbstractItemModel>
#include <QDockWidget>
#include <QObject>
#include <QPointer>
#include <QSortFilterProxyModel>
#include <QWidget>

#include <atomic>
#include <functional>
#include <memory>
#include <utility>
#include <vector>


class QLabel;
class QLineEdit;
class QMenu;
class QTemporaryDir;
class QToolButton;
class QTreeView;

namespace wplus::archives {

// The files of an archive as a folder tree: folders that only appear in paths are made, sizes of
// folders are the sums of what they hold. Flat arrays of nodes, no item objects (100,000 files).
class ArchiveModel : public QAbstractItemModel
{
    Q_OBJECT

public:
    enum Column { Name, Size, Packed, Modified, Method, ColumnCount };
    static constexpr int SortRole = Qt::UserRole + 1;
    static constexpr int EntryRole = Qt::UserRole + 2; // index into the listing's entries, -1 for made folders

    explicit ArchiveModel(QObject *parent = nullptr);
    void setListing(std::shared_ptr<const ArchiveListing> listing);
    const ArchiveListing *listing() const { return m_listing.get(); }
    int files() const { return m_files; }
    int folders() const { return m_folders; }
    qint64 totalSize() const { return m_nodes.empty() ? 0 : m_nodes[0].size; }
    qint64 totalPacked() const { return m_nodes.empty() ? 0 : m_nodes[0].packed; }

    // The path of a row (folders made from paths too), and the entries at and below it.
    QString pathOf(const QModelIndex &index) const;
    void collectEntries(const QModelIndex &index, std::vector<int> &entries) const;

    QModelIndex index(int row, int column, const QModelIndex &parent = {}) const override;
    QModelIndex parent(const QModelIndex &child) const override;
    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

private:
    struct Node
    {
        QString name;
        int parent = -1;
        int row = 0;
        int entry = -1; // -1: a folder only seen in paths (or the root)
        bool folder = false;
        qint64 size = 0;   // folders: sums (-1 once one part is unknown)
        qint64 packed = 0;
        std::vector<int> children;
    };
    int nodeOf(const QModelIndex &index) const { return index.isValid() ? int(index.internalId()) : 0; }

    std::shared_ptr<const ArchiveListing> m_listing;
    std::vector<Node> m_nodes; // [0]: the root
    int m_files = 0;
    int m_folders = 0;
};

// Folders before files, then by the column's value.
class ArchiveSortModel : public QSortFilterProxyModel
{
    Q_OBJECT

public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

protected:
    bool lessThan(const QModelIndex &left, const QModelIndex &right) const override;
};

// The dock's content: a summary, a filter, the tree and a line for what is being unpacked.
class ArchivePanel : public QWidget
{
    Q_OBJECT

public:
    explicit ArchivePanel(QWidget *parent = nullptr);
    void showListing(std::shared_ptr<const ArchiveListing> listing);
    void showBusy(const QString &text);
    ArchiveModel *model() const { return m_model; }
    QTreeView *view() const { return m_view; }
    QString summary() const;
    // The line below the tree: unpacking (with a Cancel button) or what came of it.
    void showMessage(const QString &text, bool cancellable);
    QString message() const;
    // The context menu for the selected rows (view indexes), filled into `menu` (for tests).
    void fillContextMenu(QMenu *menu);

signals:
    // An entry with a header in the file (ArchiveEntry::offset) was clicked.
    void entryActivated(qint64 offset);
    void openRequested(const QList<int> &entries);
    // `base`: the folder the selection is in; the files keep their paths below it.
    void extractRequested(const QList<int> &entries, const QString &base);
    void extractAllRequested();
    void informationRequested(int entry, const QString &path);
    void cancelRequested();

private:
    QModelIndexList selectedRows() const; // in the source model
    void openSelection();

    QLabel *m_summary;
    QLineEdit *m_filter;
    QTreeView *m_view;
    ArchiveModel *m_model;
    ArchiveSortModel *m_sorted;
    QLabel *m_message;
    QToolButton *m_cancel;
};

// Tools > Archive Contents: while the active document is an archive (recognized by
// its content: ZIP also as .docx/.xlsx/.jar/save games, TAR, GZIP, RAR, CAB ...), a dock lists
// its files; a click on one shows its header in the hex view.
class ArchivesPlugin : public QObject, public Plugin
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    ArchivesPlugin();
    ~ArchivesPlugin() override;
    QString id() const override { return QStringLiteral("org.wplus.archives"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;
    // Which unpacking programs are used, and own paths for them.
    PluginSettingsPage *createSettingsPage(QWidget *parent) override;
    std::vector<ExternalTool> tools() const { return externalTools(m_toolSettings); }

    // For tests: the dock (nullptr until an archive was shown) and its panel.
    QDockWidget *dock() const { return m_dock; }
    ArchivePanel *panel() const { return m_panel; }
    bool isListing() const { return m_running; }
    bool isUnpacking() const { return bool(m_jobCancelled); }

    // Step 3: unpacks entries into a temporary folder and opens them read-only in tabs.
    void openEntries(const QList<int> &entries);
    // Unpacks entries into `folder`, their paths below `base` kept (empty: the whole path);
    // existing files are replaced.
    void extractEntries(const QList<int> &entries, const QString &base, const QString &folder);
    // The Information dialog of an entry (or a folder only seen in paths: entry -1).
    void showInformation(int entry, const QString &path);

private:
    void update();
    void ensureDock();
    void setShown(bool shown);
    void cancel();
    // Asks for a folder (and whether to replace existing files), then extracts.
    void askAndExtract(const QList<int> &entries, const QString &base);
    // Runs an unpacking job; `done` gets its result on the GUI thread.
    void runJob(std::vector<std::pair<int, QString>> targets, const QString &title,
                std::function<void(const ExtractResult &result)> done);

    PluginHost *m_host = nullptr;
    // The listed archive, for unpacking.
    std::shared_ptr<const ArchiveListing> m_listing;
    Reader m_read;
    qint64 m_size = 0;
    QString m_path;
    ToolSettings m_toolSettings;
    std::unique_ptr<QTemporaryDir> m_temp; // files opened from archives
    int m_opened = 0;
    std::shared_ptr<std::atomic_bool> m_jobCancelled; // set while a job runs
    ProgressReporter *m_jobProgress = nullptr;
    QPointer<QAction> m_toggle;
    QPointer<QDockWidget> m_dock;
    QPointer<ArchivePanel> m_panel;
    QString m_listedKey; // file and size of the listed document
    bool m_listedVisible = false; // whether it showed the panel (a program without archives does not)
    std::shared_ptr<std::atomic_bool> m_cancelled;
    quint64 m_generation = 0;
    bool m_running = false;
    ProgressReporter *m_progress = nullptr;
};

} // namespace wplus::archives
