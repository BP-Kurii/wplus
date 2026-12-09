#include "ArchivesPlugin.h"

#include "ArchiveInfo.h"
#include "ExternalTools.h"
#include "../SimpleSettingsPage.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QDockWidget>
#include <QCheckBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QMenu>
#include <QMessageBox>
#include <QTemporaryDir>
#include <QToolButton>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMainWindow>
#include <QThreadPool>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>

namespace wplus::archives {

namespace {

constexpr int FolderRole = Qt::UserRole + 3;

QString sizeText(qint64 bytes)
{
    return bytes < 0 ? QString() : QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}

} // namespace

// ---------------------------------------------------------------- the model

ArchiveModel::ArchiveModel(QObject *parent)
    : QAbstractItemModel(parent)
{
}

void ArchiveModel::setListing(std::shared_ptr<const ArchiveListing> listing)
{
    beginResetModel();
    m_listing = std::move(listing);
    m_nodes.clear();
    m_files = 0;
    m_folders = 0;
    m_nodes.push_back(Node{{}, -1, 0, -1, true, 0, 0, {}});
    if (m_listing) {
        QHash<QString, int> folders; // full path -> node
        const auto addNode = [this](int parent, const QString &name, int entry, bool folder) {
            Node node;
            node.name = name;
            node.parent = parent;
            node.entry = entry;
            node.folder = folder;
            node.row = int(m_nodes[size_t(parent)].children.size());
            m_nodes.push_back(std::move(node));
            const int index = int(m_nodes.size()) - 1;
            m_nodes[size_t(parent)].children.push_back(index);
            return index;
        };
        const auto &entries = m_listing->entries;
        for (int i = 0; i < int(entries.size()); ++i) {
            const ArchiveEntry &entry = entries[size_t(i)];
            const QStringList parts = entry.path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
            if (parts.isEmpty())
                continue;
            int parent = 0;
            QString path;
            for (int p = 0; p + 1 < parts.size(); ++p) { // the folders on the way
                path += parts[p] + QLatin1Char('/');
                int &folder = folders[path];
                if (folder == 0)
                    folder = addNode(parent, parts[p], -1, true);
                parent = folder;
            }
            if (entry.directory) {
                int &folder = folders[path + parts.last() + QLatin1Char('/')];
                if (folder == 0)
                    folder = addNode(parent, parts.last(), i, true);
                else
                    m_nodes[size_t(folder)].entry = i; // seen in a path before
                continue;
            }
            const int file = addNode(parent, parts.last(), i, false);
            m_nodes[size_t(file)].size = entry.size;
            m_nodes[size_t(file)].packed = entry.packedSize;
            ++m_files;
        }
        m_folders = int(folders.size());
        // Folder sums: children come after their parents.
        for (int n = int(m_nodes.size()) - 1; n > 0; --n) {
            Node &parent = m_nodes[size_t(m_nodes[size_t(n)].parent)];
            const Node &node = m_nodes[size_t(n)];
            parent.size = node.size < 0 || parent.size < 0 ? -1 : parent.size + node.size;
            parent.packed = node.packed < 0 || parent.packed < 0 ? -1 : parent.packed + node.packed;
        }
    }
    endResetModel();
}

QString ArchiveModel::pathOf(const QModelIndex &index) const
{
    QStringList parts;
    for (int node = nodeOf(index); node > 0 && node < int(m_nodes.size()); node = m_nodes[size_t(node)].parent)
        parts.prepend(m_nodes[size_t(node)].name);
    return parts.join(QLatin1Char('/'));
}

void ArchiveModel::collectEntries(const QModelIndex &index, std::vector<int> &entries) const
{
    std::vector<int> pending{nodeOf(index)};
    while (!pending.empty()) {
        const int node = pending.back();
        pending.pop_back();
        if (node < 0 || node >= int(m_nodes.size()))
            continue;
        if (m_nodes[size_t(node)].entry >= 0)
            entries.push_back(m_nodes[size_t(node)].entry);
        pending.insert(pending.end(), m_nodes[size_t(node)].children.rbegin(), m_nodes[size_t(node)].children.rend());
    }
}

QModelIndex ArchiveModel::index(int row, int column, const QModelIndex &parent) const
{
    const int node = nodeOf(parent);
    if (column < 0 || column >= ColumnCount || node >= int(m_nodes.size()) || row < 0
        || row >= int(m_nodes[size_t(node)].children.size()))
        return {};
    return createIndex(row, column, quintptr(m_nodes[size_t(node)].children[size_t(row)]));
}

QModelIndex ArchiveModel::parent(const QModelIndex &child) const
{
    if (!child.isValid())
        return {};
    const int parent = m_nodes[size_t(nodeOf(child))].parent;
    if (parent <= 0)
        return {};
    return createIndex(m_nodes[size_t(parent)].row, 0, quintptr(parent));
}

int ArchiveModel::rowCount(const QModelIndex &parent) const
{
    if (parent.column() > 0 || m_nodes.empty())
        return 0;
    return int(m_nodes[size_t(nodeOf(parent))].children.size());
}

int ArchiveModel::columnCount(const QModelIndex &) const
{
    return ColumnCount;
}

QVariant ArchiveModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return {};
    const Node &node = m_nodes[size_t(nodeOf(index))];
    const ArchiveEntry *entry = node.entry >= 0 && m_listing ? &m_listing->entries[size_t(node.entry)] : nullptr;
    switch (role) {
    case Qt::DisplayRole:
        switch (index.column()) {
        case Name:
            return entry && !entry->link.isEmpty() ? tr("%1 → %2").arg(node.name, entry->link) : node.name;
        case Size:
            return sizeText(node.size);
        case Packed:
            return sizeText(node.packed);
        case Modified:
            return entry && entry->modified.isValid() ? QLocale().toString(entry->modified, QLocale::ShortFormat) : QString();
        case Method:
            if (!entry)
                return {};
            return entry->encrypted ? tr("%1, encrypted").arg(entry->method.isEmpty() ? tr("Store") : entry->method) : entry->method;
        }
        return {};
    case Qt::ToolTipRole:
        if (index.column() == Size || index.column() == Packed) {
            const qint64 bytes = index.column() == Size ? node.size : node.packed;
            return bytes < 0 ? QVariant() : QVariant(tr("%L1 bytes").arg(bytes));
        }
        return entry ? entry->path : QVariant();
    case Qt::DecorationRole:
        if (index.column() == Name) {
            static const QFileIconProvider icons;
            return icons.icon(node.folder ? QAbstractFileIconProvider::Folder : QAbstractFileIconProvider::File);
        }
        return {};
    case Qt::TextAlignmentRole:
        return index.column() == Size || index.column() == Packed ? QVariant(Qt::AlignRight | Qt::AlignVCenter) : QVariant();
    case SortRole:
        switch (index.column()) {
        case Size:
            return node.size;
        case Packed:
            return node.packed;
        case Modified:
            return entry && entry->modified.isValid() ? entry->modified.toMSecsSinceEpoch() : qint64(0);
        case Method:
            return entry ? entry->method : QString();
        default:
            return node.name;
        }
    case EntryRole:
        return node.entry;
    case FolderRole:
        return node.folder;
    default:
        return {};
    }
}

QVariant ArchiveModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case Name: return tr("Name");
    case Size: return tr("Size");
    case Packed: return tr("Packed");
    case Modified: return tr("Modified");
    case Method: return tr("Method");
    default: return {};
    }
}

bool ArchiveSortModel::lessThan(const QModelIndex &left, const QModelIndex &right) const
{
    const bool leftFolder = left.data(FolderRole).toBool();
    const bool rightFolder = right.data(FolderRole).toBool();
    if (leftFolder != rightFolder) // folders first, in both directions
        return sortOrder() == Qt::AscendingOrder ? leftFolder : rightFolder;
    const QVariant a = left.data(ArchiveModel::SortRole);
    const QVariant b = right.data(ArchiveModel::SortRole);
    if (a.typeId() == QMetaType::LongLong && b.typeId() == QMetaType::LongLong)
        return a.toLongLong() < b.toLongLong();
    return QString::localeAwareCompare(a.toString(), b.toString()) < 0;
}

// ---------------------------------------------------------------- the panel

ArchivePanel::ArchivePanel(QWidget *parent)
    : QWidget(parent)
    , m_summary(new QLabel(this))
    , m_filter(new QLineEdit(this))
    , m_view(new QTreeView(this))
    , m_model(new ArchiveModel(this))
    , m_sorted(new ArchiveSortModel(this))
    , m_message(new QLabel(this))
    , m_cancel(new QToolButton(this))
{
    m_summary->setObjectName(QStringLiteral("archiveSummary"));
    m_summary->setWordWrap(true);
    m_summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_filter->setObjectName(QStringLiteral("archiveFilter"));
    m_filter->setPlaceholderText(tr("Filter by name"));
    m_filter->setClearButtonEnabled(true);
    m_sorted->setSourceModel(m_model);
    m_sorted->setSortRole(ArchiveModel::SortRole);
    m_sorted->setRecursiveFilteringEnabled(true);
    m_sorted->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_sorted->setFilterKeyColumn(ArchiveModel::Name);
    m_view->setObjectName(QStringLiteral("archiveTree"));
    m_view->setModel(m_sorted);
    m_view->setUniformRowHeights(true);
    m_view->setSortingEnabled(true);
    m_view->sortByColumn(ArchiveModel::Name, Qt::AscendingOrder);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->header()->setStretchLastSection(false);
    m_view->header()->setSectionResizeMode(ArchiveModel::Name, QHeaderView::Stretch);
    for (int column = ArchiveModel::Size; column < ArchiveModel::ColumnCount; ++column)
        m_view->header()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_sorted->setFilterFixedString(text);
        if (!text.isEmpty() && m_sorted->rowCount() < 200)
            m_view->expandAll(); // the matches in their folders
    });
    // A click shows the entry's header in the hex view; a double click (Enter) opens a file.
    connect(m_view, &QTreeView::clicked, this, [this](const QModelIndex &index) {
        const int entry = index.data(ArchiveModel::EntryRole).toInt();
        const ArchiveListing *listing = m_model->listing();
        if (listing && entry >= 0 && entry < int(listing->entries.size()) && listing->entries[size_t(entry)].offset >= 0)
            emit entryActivated(listing->entries[size_t(entry)].offset);
    });
    connect(m_view, &QTreeView::activated, this, [this](const QModelIndex &index) {
        if (!index.data(FolderRole).toBool())
            openSelection();
    });
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_view, &QWidget::customContextMenuRequested, this, [this](const QPoint &at) {
        QMenu menu(this);
        fillContextMenu(&menu);
        menu.exec(m_view->viewport()->mapToGlobal(at));
    });
    m_message->setObjectName(QStringLiteral("archiveMessage"));
    m_message->setWordWrap(true);
    m_message->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_message->hide();
    m_cancel->setObjectName(QStringLiteral("archiveCancel"));
    m_cancel->setText(tr("Cancel"));
    m_cancel->hide();
    connect(m_cancel, &QToolButton::clicked, this, &ArchivePanel::cancelRequested);
    auto *messageRow = new QHBoxLayout;
    messageRow->setContentsMargins(0, 0, 0, 0);
    messageRow->addWidget(m_message, 1);
    messageRow->addWidget(m_cancel);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_summary);
    layout->addWidget(m_filter);
    layout->addWidget(m_view, 1);
    layout->addLayout(messageRow);
}

QModelIndexList ArchivePanel::selectedRows() const
{
    QModelIndexList rows;
    for (const QModelIndex &index : m_view->selectionModel()->selectedRows())
        rows << m_sorted->mapToSource(index);
    if (rows.isEmpty() && m_view->currentIndex().isValid())
        rows << m_sorted->mapToSource(m_view->currentIndex().siblingAtColumn(0));
    return rows;
}

void ArchivePanel::openSelection()
{
    QList<int> files;
    for (const QModelIndex &row : selectedRows()) {
        const int entry = row.data(ArchiveModel::EntryRole).toInt();
        if (entry >= 0 && !row.data(FolderRole).toBool())
            files << entry;
    }
    if (!files.isEmpty())
        emit openRequested(files);
}

void ArchivePanel::fillContextMenu(QMenu *menu)
{
    const QModelIndexList rows = selectedRows();
    const ArchiveListing *listing = m_model->listing();
    bool anyFile = false;
    for (const QModelIndex &row : rows)
        anyFile = anyFile || (!row.data(FolderRole).toBool() && row.data(ArchiveModel::EntryRole).toInt() >= 0);
    QAction *open = menu->addAction(tr("Open"), this, &ArchivePanel::openSelection);
    open->setObjectName(QStringLiteral("archiveOpen"));
    open->setEnabled(anyFile);
    open->setToolTip(tr("Opens the file read-only in a tab"));
    QFont bold = open->font();
    bold.setBold(true);
    open->setFont(bold);
    QAction *extract = menu->addAction(tr("Extract..."), this, [this, rows] {
        // The files of the selection, folders with all they hold; their paths kept below the
        // folder the selection is in.
        QList<int> entries;
        std::vector<int> collected;
        QStringList parents;
        for (const QModelIndex &row : rows) {
            m_model->collectEntries(row, collected);
            parents << m_model->pathOf(row).section(QLatin1Char('/'), 0, -2);
        }
        QString base = parents.value(0);
        for (const QString &parent : parents)
            while (!base.isEmpty() && parent != base && !parent.startsWith(base + QLatin1Char('/')))
                base = base.section(QLatin1Char('/'), 0, -2);
        for (const int entry : collected)
            if (!entries.contains(entry))
                entries << entry;
        emit extractRequested(entries, base);
    });
    extract->setObjectName(QStringLiteral("archiveExtract"));
    extract->setEnabled(!rows.isEmpty());
    QAction *all = menu->addAction(tr("Extract All..."), this, &ArchivePanel::extractAllRequested);
    all->setObjectName(QStringLiteral("archiveExtractAll"));
    all->setEnabled(listing && !listing->entries.empty());
    menu->addSeparator();
    const int single = rows.size() == 1 ? rows[0].data(ArchiveModel::EntryRole).toInt() : -1;
    const qint64 offset = listing && single >= 0 && single < int(listing->entries.size()) ? listing->entries[size_t(single)].offset : -1;
    QAction *header = menu->addAction(tr("Show Header in Hex View"), this, [this, offset] { emit entryActivated(offset); });
    header->setObjectName(QStringLiteral("archiveShowHeader"));
    header->setEnabled(offset >= 0);
    QAction *copy = menu->addAction(tr("Copy Path"), this, [this, rows] {
        QStringList paths;
        for (const QModelIndex &row : rows)
            paths << m_model->pathOf(row);
        QGuiApplication::clipboard()->setText(paths.join(QLatin1Char('\n')));
    });
    copy->setObjectName(QStringLiteral("archiveCopyPath"));
    copy->setEnabled(!rows.isEmpty());
    menu->addSeparator();
    QAction *info = menu->addAction(tr("Information"), this, [this, rows] {
        emit informationRequested(rows[0].data(ArchiveModel::EntryRole).toInt(), m_model->pathOf(rows[0]));
    });
    info->setObjectName(QStringLiteral("archiveInformation"));
    info->setEnabled(rows.size() == 1);
}

void ArchivePanel::showMessage(const QString &text, bool cancellable)
{
    m_message->setText(text);
    m_message->setVisible(!text.isEmpty());
    m_cancel->setVisible(cancellable);
}

QString ArchivePanel::message() const
{
    return m_message->text();
}

void ArchivePanel::showBusy(const QString &text)
{
    m_model->setListing(nullptr);
    m_summary->setText(text);
}

void ArchivePanel::showListing(std::shared_ptr<const ArchiveListing> listing)
{
    m_model->setListing(std::move(listing));
    if (m_sorted->rowCount() == 1)
        m_view->expand(m_sorted->index(0, 0)); // one folder at the top: open it
    m_summary->setText(summary());
    if (!m_filter->text().isEmpty())
        m_sorted->setFilterFixedString(m_filter->text());
}

QString ArchivePanel::summary() const
{
    const ArchiveListing *listing = m_model->listing();
    if (!listing)
        return m_summary->text();
    QStringList lines;
    if (!listing->entries.empty()) {
        QString line = tr("%1: %n file(s)", nullptr, m_model->files()).arg(kindName(listing->kind));
        if (m_model->folders() > 0)
            line += tr(", %n folder(s)", nullptr, m_model->folders());
        if (m_model->totalSize() >= 0)
            line += QStringLiteral(", ") + sizeText(m_model->totalSize());
        if (m_model->totalPacked() >= 0 && m_model->totalPacked() != m_model->totalSize())
            line += QStringLiteral(" ") + tr("(packed %1)").arg(sizeText(m_model->totalPacked()));
        lines << line;
    } else {
        lines << kindName(listing->kind);
    }
    if (!listing->note.isEmpty())
        lines << listing->note;
    if (!listing->error.isEmpty())
        lines << listing->error;
    return lines.join(QLatin1Char('\n'));
}

// ---------------------------------------------------------------- the plugin

ArchivesPlugin::ArchivesPlugin() = default;

ArchivesPlugin::~ArchivesPlugin()
{
    cancel();
    if (m_jobCancelled)
        *m_jobCancelled = true;
    delete m_dock.data();
}

QString ArchivesPlugin::name() const
{
    return tr("Archive Contents");
}

QString ArchivesPlugin::description() const
{
    return tr("Lists the files of archives in a panel beside the hex view: ZIP (also Word, Excel, JAR, APK and save games "
              "that are ZIP files), 7z, RAR, CAB, MSI, ISO images (also UDF), ARJ, LZH, TAR (also in GZIP, XZ, BZIP2, Zstandard), GZIP, XZ, BZIP2, Zstandard, OLE files, also inside "
              "programs "
              "(self-extractors, IExpress, WiX "
              "Burn, NSIS installers), recognized by their content, not their name. "
              "Files can be opened read-only, extracted and inspected.");
}

void ArchivesPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    m_toggle = host.addViewAction({}, tr("Archive Contents"), QStringLiteral("archiveContents"));
    m_toggle->setCheckable(true);
    m_toggle->setChecked(host.value(QStringLiteral("show"), true).toBool());
    m_toggle->setToolTip(tr("Shows the files of an archive while one is the active document"));
    connect(m_toggle, &QAction::toggled, this, [this](bool on) {
        if (m_host)
            m_host->setValue(QStringLiteral("show"), on);
        m_listedKey.clear();
        update();
    });
    m_toolSettings.disabled = host.value(QStringLiteral("disabledTools")).toStringList();
    const QVariantMap paths = host.value(QStringLiteral("toolPaths")).toMap();
    for (auto it = paths.begin(); it != paths.end(); ++it)
        m_toolSettings.paths.insert(it.key(), it.value().toString());
    host.setActiveDocumentListener([this] { update(); });
    QTimer::singleShot(0, this, &ArchivesPlugin::update); // a document open already
}

PluginSettingsPage *ArchivesPlugin::createSettingsPage(QWidget *parent)
{
    auto *page = new SimpleSettingsPage(parent);
    auto *layout = new QVBoxLayout(page);
    auto *intro = new QLabel(tr("What w+ cannot unpack itself (RAR compression, PPMd, Quantum ...) it unpacks through "
                                "these programs when they are installed, in this order. Encrypted files are never unpacked."),
                             page);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto *grid = new QGridLayout;
    struct Row
    {
        QString id;
        QCheckBox *use;
        QLineEdit *path;
    };
    auto rows = std::make_shared<std::vector<Row>>();
    int line = 0;
    for (const ToolKind kind : allTools()) {
#ifndef Q_OS_WIN
        if (kind == ToolKind::WinRar || kind == ToolKind::Bandizip)
            continue;
#endif
        const QString id = toolId(kind);
        auto *use = new QCheckBox(toolName(kind), page);
        use->setObjectName(QStringLiteral("archiveTool_") + id);
        use->setChecked(!m_toolSettings.disabled.contains(id));
        auto *path = new QLineEdit(QDir::toNativeSeparators(m_toolSettings.paths.value(id)), page);
        path->setObjectName(QStringLiteral("archiveToolPath_") + id);
        const QString found = findTool(kind);
        path->setPlaceholderText(found.isEmpty() ? tr("not found") : QDir::toNativeSeparators(found));
        path->setToolTip(tr("Leave empty to use the program found on this computer"));
        path->setClearButtonEnabled(true);
        auto *browse = new QToolButton(page);
        browse->setText(QStringLiteral("..."));
        browse->setToolTip(tr("Choose the program"));
        connect(browse, &QToolButton::clicked, path, [path, page] {
            const QString chosen = QFileDialog::getOpenFileName(page, tr("Choose the Program"), path->text());
            if (!chosen.isEmpty())
                path->setText(QDir::toNativeSeparators(chosen));
        });
        grid->addWidget(use, line, 0);
        grid->addWidget(path, line, 1);
        grid->addWidget(browse, line, 2);
        rows->push_back({id, use, path});
        ++line;
    }
    grid->setColumnStretch(1, 1);
    layout->addLayout(grid);
    layout->addStretch();
    page->onApply([this, rows] {
        ToolSettings settings;
        QVariantMap paths;
        for (const Row &row : *rows) {
            if (!row.use->isChecked())
                settings.disabled << row.id;
            if (const QString path = QDir::fromNativeSeparators(row.path->text().trimmed()); !path.isEmpty()) {
                settings.paths.insert(row.id, path);
                paths.insert(row.id, path);
            }
        }
        m_toolSettings = settings;
        if (m_host) {
            m_host->setValue(QStringLiteral("disabledTools"), settings.disabled);
            m_host->setValue(QStringLiteral("toolPaths"), paths);
        }
    });
    return page;
}

void ArchivesPlugin::shutdown()
{
    cancel();
    if (m_jobCancelled)
        *m_jobCancelled = true;
    m_jobCancelled.reset();
    if (m_jobProgress) {
        m_jobProgress->finish();
        m_jobProgress = nullptr;
    }
    if (m_host)
        m_host->setActiveDocumentListener({});
    delete m_dock.data();
    m_listedKey.clear();
    m_host = nullptr;
}

void ArchivesPlugin::cancel()
{
    if (m_cancelled)
        *m_cancelled = true;
    m_cancelled.reset();
    ++m_generation;
    m_running = false;
    if (m_progress) {
        m_progress->finish();
        m_progress = nullptr;
    }
}

void ArchivesPlugin::setShown(bool shown)
{
    if (shown)
        ensureDock();
    if (m_dock)
        m_dock->setVisible(shown);
}

void ArchivesPlugin::ensureDock()
{
    if (m_dock)
        return;
    auto *window = m_host ? qobject_cast<QMainWindow *>(m_host->window()) : nullptr;
    m_dock = new QDockWidget(tr("Archive Contents"), window);
    m_dock->setObjectName(QStringLiteral("archiveContents"));
    m_dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable); // off: View menu
    m_panel = new ArchivePanel(m_dock);
    m_dock->setWidget(m_panel);
    connect(m_panel, &ArchivePanel::entryActivated, this, [this](qint64 offset) {
        EditorAccess *editor = m_host ? m_host->activeEditor() : nullptr;
        if (editor && offset >= 0 && offset <= editor->size())
            editor->setSelection(offset, offset); // the hex view follows
    });
    connect(m_panel, &ArchivePanel::openRequested, this, &ArchivesPlugin::openEntries);
    connect(m_panel, &ArchivePanel::extractRequested, this, &ArchivesPlugin::askAndExtract);
    connect(m_panel, &ArchivePanel::extractAllRequested, this, [this] {
        if (!m_listing)
            return;
        QList<int> all;
        for (int i = 0; i < int(m_listing->entries.size()); ++i)
            all << i;
        askAndExtract(all, {});
    });
    connect(m_panel, &ArchivePanel::informationRequested, this, &ArchivesPlugin::showInformation);
    connect(m_panel, &ArchivePanel::cancelRequested, this, [this] {
        if (m_jobCancelled)
            *m_jobCancelled = true;
    });
    if (!window)
        return;
    // Below the data inspector, when it is docked.
    auto *inspector = window->findChild<QDockWidget *>(QStringLiteral("dataInspector"));
    const Qt::DockWidgetArea area = inspector && !inspector->isFloating() ? window->dockWidgetArea(inspector) : Qt::NoDockWidgetArea;
    if (area != Qt::NoDockWidgetArea) {
        window->addDockWidget(area, m_dock);
        window->splitDockWidget(inspector, m_dock, Qt::Vertical);
    } else {
        window->addDockWidget(Qt::RightDockWidgetArea, m_dock);
    }
}

void ArchivesPlugin::update()
{
    if (!m_host)
        return;
    EditorAccess *editor = m_host->activeEditor();
    if (!editor || !m_toggle || !m_toggle->isChecked()) {
        cancel();
        m_listedKey.clear();
        setShown(false);
        return;
    }
    const qint64 size = editor->size();
    const QString path = editor->filePath();
    const QString name = path.isEmpty() ? editor->displayName() : path;
    // The same file unchanged on disk: the list stands.
    const QString key = name + QLatin1Char('\n') + QString::number(size) + QLatin1Char('\n')
                        + (path.isEmpty() ? QString() : QString::number(QFileInfo(path).lastModified().toMSecsSinceEpoch()));
    if (key == m_listedKey) {
        setShown(m_listedVisible);
        return;
    }
    const Reader read = editor->textReader();
    const QByteArray head = read(0, std::min<qint64>(size, kDetectionHead));
    ArchiveKind kind = detectArchive(head);
    // A program may carry archives (self-extracting, installers): the panel only appears when
    // the search finds one.
    const bool program = kind == ArchiveKind::None && mayHoldArchives(head);
    if (program)
        kind = ArchiveKind::Program;
    cancel();
    if (kind == ArchiveKind::None) {
        m_listedKey.clear();
        setShown(false);
        return;
    }
    m_listedKey = key;
    m_listedVisible = !program;
    setShown(!program);
    if (!program)
        m_panel->showBusy(tr("Reading the archive ..."));
    m_cancelled = std::make_shared<std::atomic_bool>(false);
    m_running = true;
    const quint64 generation = ++m_generation;
    if (kind == ArchiveKind::Gzip) { // the whole content is unpacked to find the files
        m_progress = m_host->beginProgress(tr("Listing %1").arg(QFileInfo(name).fileName()));
        m_progress->setRange(100);
    }
    QPointer<ArchivesPlugin> receiver(this);
    m_listing.reset();
    QThreadPool::globalInstance()->start([receiver, generation, kind, name, path, size, read, cancelled = m_cancelled] {
        int lastPercent = -1;
        const auto progress = [&](qint64 done) {
            const int percent = size > 0 ? int(done * 100 / size) : 100;
            if (percent == lastPercent)
                return;
            lastPercent = percent;
            QMetaObject::invokeMethod(qApp, [receiver, generation, percent, name] {
                if (!receiver || receiver->m_generation != generation || !receiver->m_running)
                    return;
                // Programs only report progress when they unpack (an installer's files): the
                // bar appears then, not for every program opened.
                if (!receiver->m_progress && percent < 100) {
                    receiver->m_progress = receiver->m_host->beginProgress(tr("Listing %1").arg(QFileInfo(name).fileName()));
                    receiver->m_progress->setRange(100);
                }
                if (receiver->m_progress)
                    receiver->m_progress->setValue(percent);
            });
        };
        auto listing = std::make_shared<const ArchiveListing>(listArchive(kind, name, size, read, *cancelled, progress));
        if (*cancelled)
            return;
        QMetaObject::invokeMethod(qApp, [receiver, generation, listing, read, size, path] {
            if (!receiver || receiver->m_generation != generation)
                return;
            receiver->m_running = false;
            receiver->m_listing = listing;
            receiver->m_read = read;
            receiver->m_size = size;
            receiver->m_path = path;
            if (receiver->m_progress) {
                receiver->m_progress->finish();
                receiver->m_progress = nullptr;
            }
            receiver->m_listedVisible = listing->kind != ArchiveKind::None; // a program without archives: none
            receiver->setShown(receiver->m_listedVisible);
            if (receiver->m_panel && receiver->m_listedVisible)
                receiver->m_panel->showListing(listing);
        });
    });
}

// ---------------------------------------------------------------- unpacking (step 3)

void ArchivesPlugin::runJob(std::vector<std::pair<int, QString>> targets, const QString &title,
                            std::function<void(const ExtractResult &result)> done)
{
    if (!m_listing || !m_host || !m_panel)
        return;
    if (m_jobCancelled) {
        m_panel->showMessage(tr("Files are being unpacked; wait until that is done or cancel it."), true);
        return;
    }
    ExtractJob job;
    job.listing = m_listing;
    job.read = m_read;
    job.fileSize = m_size;
    // 7-Zip reads the archive from the disk: only when it is the file shown, unchanged.
    if (!m_path.isEmpty() && QFileInfo(m_path).size() == m_size)
        job.archivePath = m_path;
    job.tools = tools();
    qint64 total = 0;
    for (const auto &[entry, target] : targets)
        if (entry >= 0 && entry < int(m_listing->entries.size()) && m_listing->entries[size_t(entry)].size > 0)
            total += m_listing->entries[size_t(entry)].size;
    job.targets = std::move(targets);
    m_jobCancelled = std::make_shared<std::atomic_bool>(false);
    m_jobProgress = m_host->beginProgress(title);
    m_jobProgress->setRange(total);
    m_jobProgress->setFormat(ProgressReporter::Format::Percent);
    m_panel->showMessage(title + QStringLiteral(" ..."), true);
    QPointer<ArchivesPlugin> receiver(this);
    const std::shared_ptr<std::atomic_bool> cancelled = m_jobCancelled;
    QThreadPool::globalInstance()->start([receiver, job, cancelled, total, done] {
        int lastPercent = -1;
        const ExtractResult result = extractFiles(job, *cancelled, [&](qint64 written) {
            const int percent = total > 0 ? int(std::min<qint64>(written, total) * 100 / total) : 0;
            if (percent == lastPercent)
                return;
            lastPercent = percent;
            QMetaObject::invokeMethod(qApp, [receiver, cancelled, written] {
                if (receiver && receiver->m_jobCancelled == cancelled && receiver->m_jobProgress)
                    receiver->m_jobProgress->setValue(written);
            });
        });
        QMetaObject::invokeMethod(qApp, [receiver, cancelled, result, done] {
            if (!receiver || receiver->m_jobCancelled != cancelled)
                return;
            receiver->m_jobCancelled.reset();
            if (receiver->m_jobProgress) {
                receiver->m_jobProgress->finish();
                receiver->m_jobProgress = nullptr;
            }
            if (receiver->m_panel)
                receiver->m_panel->showMessage({}, false);
            done(result);
        });
    });
}

namespace {

// The message after a job: cancelled, or the files that failed (the first few).
QString jobMessage(const ExtractResult &result, const QString &success)
{
    if (result.cancelled)
        return QCoreApplication::translate("wplus::archives", "Cancelled.");
    if (result.errors.isEmpty())
        return success;
    QStringList lines{QCoreApplication::translate("wplus::archives", "%n file(s) could not be unpacked:", nullptr, int(result.errors.size()))};
    lines << result.errors.mid(0, 5);
    if (result.errors.size() > 5)
        lines << QStringLiteral("...");
    return lines.join(QLatin1Char('\n'));
}

} // namespace

void ArchivesPlugin::openEntries(const QList<int> &entries)
{
    if (!m_listing || !m_host)
        return;
    if (!m_temp) {
        m_temp = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/wplus-archive-XXXXXX"));
        if (!m_temp->isValid()) {
            m_temp.reset();
            if (m_panel)
                m_panel->showMessage(tr("No temporary folder could be made for the files."), false);
            return;
        }
    }
    // Each file in a folder of its own, under its own name (the tab shows it).
    constexpr int kMost = 20;
    std::vector<std::pair<int, QString>> targets;
    for (const int entry : entries) {
        if (entry < 0 || entry >= int(m_listing->entries.size()) || m_listing->entries[size_t(entry)].directory)
            continue;
        if (int(targets.size()) == kMost)
            break;
        QString name = safeRelativePath(m_listing->entries[size_t(entry)].path).section(QLatin1Char('/'), -1);
        if (name.isEmpty())
            name = QStringLiteral("file");
        targets.emplace_back(entry, m_temp->filePath(QString::number(++m_opened) + QLatin1Char('/') + name));
    }
    const bool cut = entries.size() > kMost;
    const QString title = targets.size() == 1 ? tr("Opening %1").arg(QFileInfo(targets[0].second).fileName())
                                              : tr("Opening %n file(s)", nullptr, int(targets.size()));
    QPointer<ArchivesPlugin> self(this);
    runJob(std::move(targets), title, [self, cut](const ExtractResult &result) {
        if (!self || !self->m_host)
            return;
        for (const auto &[entry, path] : result.written)
            self->m_host->openFile(path, true);
        QString message = jobMessage(result, {});
        if (cut)
            message = (message.isEmpty() ? QString() : message + QLatin1Char('\n')) + tr("Only the first %n file(s) were opened.", nullptr, kMost);
        if (self->m_panel)
            self->m_panel->showMessage(message, false);
    });
}

void ArchivesPlugin::askAndExtract(const QList<int> &entries, const QString &base)
{
    if (!m_listing || entries.isEmpty())
        return;
    QWidget *parent = m_host ? m_host->window() : nullptr;
    const QString start = m_path.isEmpty() ? QDir::homePath() : QFileInfo(m_path).absolutePath();
    const QString folder = QFileDialog::getExistingDirectory(parent, tr("Extract To"), start);
    if (folder.isEmpty())
        return;
    // Files that are there already: ask once.
    int existing = 0;
    for (const int entry : entries) {
        if (entry < 0 || entry >= int(m_listing->entries.size()) || m_listing->entries[size_t(entry)].directory)
            continue;
        QString path = m_listing->entries[size_t(entry)].path;
        if (!base.isEmpty())
            path = path.mid(base.size() + 1);
        existing += QFileInfo::exists(QDir(folder).filePath(safeRelativePath(path))) ? 1 : 0;
    }
    if (existing > 0
        && QMessageBox::question(parent, tr("Extract To"), tr("%n file(s) exist in %1 already. Replace them?", nullptr, existing).arg(QDir::toNativeSeparators(folder)),
                                 QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
               != QMessageBox::Yes)
        return;
    extractEntries(entries, base, folder);
}

void ArchivesPlugin::extractEntries(const QList<int> &entries, const QString &base, const QString &folder)
{
    if (!m_listing)
        return;
    std::vector<std::pair<int, QString>> targets;
    const QDir target(folder);
    for (const int entry : entries) {
        if (entry < 0 || entry >= int(m_listing->entries.size()))
            continue;
        QString path = m_listing->entries[size_t(entry)].path;
        if (!base.isEmpty()) {
            if (!path.startsWith(base + QLatin1Char('/')))
                continue;
            path = path.mid(base.size() + 1);
        }
        const QString relative = safeRelativePath(path);
        if (!relative.isEmpty())
            targets.emplace_back(entry, target.filePath(relative));
    }
    QPointer<ArchivesPlugin> self(this);
    const QString shown = QDir::toNativeSeparators(folder);
    runJob(std::move(targets), tr("Extracting to %1").arg(shown), [self, shown](const ExtractResult &result) {
        if (!self || !self->m_panel)
            return;
        const int files = int(result.written.size());
        self->m_panel->showMessage(jobMessage(result, tr("%n file(s) extracted to %1.", nullptr, files).arg(shown)), false);
    });
}

void ArchivesPlugin::showInformation(int entry, const QString &path)
{
    if (!m_listing)
        return;
    ArchiveFacts facts;
    facts.name = m_path.isEmpty() ? QString() : QFileInfo(m_path).fileName();
    facts.size = m_size;
    auto *dialog = new ArchiveInfoDialog(tr("Information: %1").arg(path.section(QLatin1Char('/'), -1)),
                                         entryInformation(*m_listing, entry, path, tools()), archiveInformation(*m_listing, facts),
                                         m_host ? m_host->window() : nullptr);
    dialog->show();
}

} // namespace wplus::archives
