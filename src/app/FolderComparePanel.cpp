#include "FolderComparePanel.h"

#include "ProgressCenter.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QItemSelectionModel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QMimeData>
#include <QStyle>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

namespace wplus {

namespace {

QString sideText(const FolderEntry &entry, bool left)
{
    if (!(left ? entry.inLeft : entry.inRight))
        return {};
    if (entry.folder)
        return QStringLiteral("✓"); // there
    const qint64 size = left ? entry.leftSize : entry.rightSize;
    const qint64 time = left ? entry.leftModified : entry.rightModified;
    const QLocale locale;
    return locale.formattedDataSize(size) + QStringLiteral("  ")
         + locale.toString(QDateTime::fromMSecsSinceEpoch(time).toLocalTime(), QLocale::ShortFormat);
}

} // namespace

// ---------------------------------------------------------------- model

FolderCompareModel::FolderCompareModel(QObject *parent)
    : QAbstractItemModel(parent)
{
}

void FolderCompareModel::setComparison(std::shared_ptr<const FolderComparison> comparison)
{
    m_comparison = std::move(comparison);
    rebuild();
}

void FolderCompareModel::setShown(Filter filter, bool shown)
{
    if (m_shown[size_t(filter)] == shown)
        return;
    m_shown[size_t(filter)] = shown;
    rebuild();
}

bool FolderCompareModel::statusShown(FolderEntry::Status status) const
{
    switch (status) {
    case FolderEntry::Status::Same:
        return m_shown[ShowSame];
    case FolderEntry::Status::Different:
    case FolderEntry::Status::Error:
        return m_shown[ShowDifferent];
    case FolderEntry::Status::LeftOnly:
        return m_shown[ShowLeftOnly];
    case FolderEntry::Status::RightOnly:
        return m_shown[ShowRightOnly];
    }
    return true;
}

bool FolderCompareModel::filter(int entry)
{
    const FolderEntry &self = m_comparison->entries[size_t(entry)];
    std::vector<int> &visible = m_visible[size_t(entry)];
    for (const int child : self.children) {
        if (filter(child)) {
            m_row[size_t(child)] = int(visible.size());
            visible.push_back(child);
        }
    }
    // A folder stays while something in it is shown; a folder whose contents are all hidden
    // only when its own status is shown and it is not a mix (identical or different).
    if (!visible.empty())
        return true;
    if (self.folder && self.status == FolderEntry::Status::Different)
        return false;
    return statusShown(self.status);
}

void FolderCompareModel::rebuild()
{
    beginResetModel();
    m_visible.clear();
    m_row.clear();
    if (m_comparison) {
        if (m_folderIcon.isNull()) {
            m_folderIcon = QApplication::style()->standardIcon(QStyle::SP_DirIcon);
            m_fileIcon = QApplication::style()->standardIcon(QStyle::SP_FileIcon);
        }
        m_visible.resize(m_comparison->entries.size());
        m_row.assign(m_comparison->entries.size(), 0);
        filter(0);
    }
    endResetModel();
}

int FolderCompareModel::entryOf(const QModelIndex &index) const
{
    return index.isValid() && m_comparison ? int(index.internalId()) : -1;
}

QModelIndex FolderCompareModel::indexOf(int entry, int column) const
{
    if (!m_comparison || entry <= 0 || entry >= int(m_comparison->entries.size()))
        return {};
    const int parent = m_comparison->entries[size_t(entry)].parent;
    const std::vector<int> &siblings = m_visible[size_t(parent)];
    const int row = m_row[size_t(entry)];
    if (row >= int(siblings.size()) || siblings[size_t(row)] != entry)
        return {}; // hidden
    return createIndex(row, column, quintptr(entry));
}

QModelIndex FolderCompareModel::index(int row, int column, const QModelIndex &parent) const
{
    if (!m_comparison || column < 0 || column >= ColumnCount)
        return {};
    const int owner = parent.isValid() ? int(parent.internalId()) : 0;
    const std::vector<int> &children = m_visible[size_t(owner)];
    if (row < 0 || row >= int(children.size()))
        return {};
    return createIndex(row, column, quintptr(children[size_t(row)]));
}

QModelIndex FolderCompareModel::parent(const QModelIndex &child) const
{
    const int entry = entryOf(child);
    if (entry <= 0)
        return {};
    return indexOf(m_comparison->entries[size_t(entry)].parent);
}

int FolderCompareModel::rowCount(const QModelIndex &parent) const
{
    if (!m_comparison || (parent.isValid() && parent.column() != 0))
        return 0;
    return int(m_visible[size_t(parent.isValid() ? parent.internalId() : 0)].size());
}

int FolderCompareModel::columnCount(const QModelIndex &) const
{
    return ColumnCount;
}

QString FolderCompareModel::statusText(int entry) const
{
    const FolderEntry &e = m_comparison->entries[size_t(entry)];
    switch (e.status) {
    case FolderEntry::Status::Same:
        return tr("Identical");
    case FolderEntry::Status::Different:
        return e.folder ? tr("%n difference(s)", nullptr, e.differences) : tr("Different");
    case FolderEntry::Status::LeftOnly:
        return tr("Only left");
    case FolderEntry::Status::RightOnly:
        return tr("Only right");
    case FolderEntry::Status::Error:
        return tr("Not readable");
    }
    return {};
}

QVariant FolderCompareModel::data(const QModelIndex &index, int role) const
{
    const int entry = entryOf(index);
    if (entry <= 0)
        return {};
    const FolderEntry &e = m_comparison->entries[size_t(entry)];
    switch (role) {
    case Qt::DisplayRole:
        switch (index.column()) {
        case Name:
            return e.name;
        case Status:
            return statusText(entry);
        case Left:
            return sideText(e, true);
        case Right:
            return sideText(e, false);
        }
        break;
    case Qt::DecorationRole:
        if (index.column() == Name)
            return e.folder ? m_folderIcon : m_fileIcon;
        break;
    case Qt::ForegroundRole: {
        // Readable on light and dark palettes.
        const bool dark = QApplication::palette().color(QPalette::Base).lightness() < 128;
        switch (e.status) {
        case FolderEntry::Status::Same:
            return {};
        case FolderEntry::Status::Different:
            return dark ? QColor(0xFFB060) : QColor(0xB35C00);
        case FolderEntry::Status::LeftOnly:
            return dark ? QColor(0xC7A0F0) : QColor(0x7A3DB8);
        case FolderEntry::Status::RightOnly:
            return dark ? QColor(0x7FD39A) : QColor(0x1F7A3D);
        case FolderEntry::Status::Error:
            return dark ? QColor(0xFF7070) : QColor(0xC00000);
        }
        break;
    }
    case Qt::ToolTipRole: {
        QStringList lines;
        if (e.inLeft)
            lines << QDir::toNativeSeparators(m_comparison->leftPath(entry));
        if (e.inRight)
            lines << QDir::toNativeSeparators(m_comparison->rightPath(entry));
        return lines.join(QLatin1Char('\n'));
    }
    default:
        break;
    }
    return {};
}

QVariant FolderCompareModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case Name:
        return tr("Name");
    case Status:
        return tr("Status");
    case Left:
        return tr("Left");
    case Right:
        return tr("Right");
    }
    return {};
}

// ---------------------------------------------------------------- panel

QStringList FolderComparePanel::droppedFolders(const QMimeData *data)
{
    QStringList folders;
    if (!data || !data->hasUrls())
        return folders;
    for (const QUrl &url : data->urls())
        if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isDir())
            folders << QDir(url.toLocalFile()).absolutePath();
    return folders;
}

FolderComparePanel::FolderComparePanel(QWidget *parent)
    : QWidget(parent)
    , m_left(new QLineEdit(this))
    , m_right(new QLineEdit(this))
    , m_contents(new QCheckBox(tr("Compare c&ontents"), this))
    , m_summary(new QLabel(this))
    , m_tree(new QTreeView(this))
    , m_model(new FolderCompareModel(this))
{
    setAcceptDrops(true);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(2);

    // The folders.
    auto *folders = new QHBoxLayout;
    const auto browse = [this](QLineEdit *edit, const char *name) {
        auto *button = new QToolButton(this);
        button->setObjectName(QLatin1String(name));
        button->setText(QStringLiteral("..."));
        button->setToolTip(tr("Choose a folder"));
        connect(button, &QToolButton::clicked, this, [this, edit] {
            const QString chosen = chooseFolder(edit->text());
            if (chosen.isEmpty())
                return;
            edit->setText(QDir::toNativeSeparators(chosen));
            if (!leftFolder().isEmpty() && !rightFolder().isEmpty())
                compare();
        });
        return button;
    };
    for (QLineEdit *edit : {m_left, m_right}) {
        edit->setClearButtonEnabled(true);
        edit->installEventFilter(this); // folders dropped on it
        connect(edit, &QLineEdit::returnPressed, this, &FolderComparePanel::compare);
    }
    m_left->setObjectName(QStringLiteral("folderCompareLeft"));
    m_right->setObjectName(QStringLiteral("folderCompareRight"));
    m_left->setPlaceholderText(tr("Left folder (or drop one here)"));
    m_right->setPlaceholderText(tr("Right folder (or drop one here)"));
    auto *swap = new QToolButton(this);
    swap->setObjectName(QStringLiteral("folderCompareSwap"));
    swap->setText(QStringLiteral("⇄"));
    swap->setToolTip(tr("Swap sides"));
    connect(swap, &QToolButton::clicked, this, &FolderComparePanel::swapSides);
    auto *run = new QToolButton(this);
    run->setObjectName(QStringLiteral("folderCompareRun"));
    run->setText(tr("&Compare"));
    run->setToolTip(tr("Compare the folders (again)"));
    run->setToolButtonStyle(Qt::ToolButtonTextOnly);
    connect(run, &QToolButton::clicked, this, &FolderComparePanel::compare);
    folders->addWidget(m_left, 1);
    folders->addWidget(browse(m_left, "folderCompareBrowseLeft"));
    folders->addWidget(swap);
    folders->addWidget(m_right, 1);
    folders->addWidget(browse(m_right, "folderCompareBrowseRight"));
    folders->addWidget(run);
    layout->addLayout(folders);

    // What is shown.
    auto *filters = new QHBoxLayout;
    const auto copyButton = [this, filters](const QString &text, const QString &tip, const char *name, FolderSide from) {
        auto *button = new QToolButton(this);
        button->setObjectName(QLatin1String(name));
        button->setText(text);
        button->setToolTip(tip);
        button->setAutoRaise(true);
        button->setEnabled(false);
        connect(button, &QToolButton::clicked, this, [this, from] { copySelection(from); });
        filters->addWidget(button);
        return button;
    };
    m_copyRight = copyButton(tr("Copy →"), tr("Copies the selected files and folders from the left to the right"),
                             "folderCompareCopyRight", FolderSide::Left);
    m_copyLeft = copyButton(tr("← Copy"), tr("Copies the selected files and folders from the right to the left"),
                            "folderCompareCopyLeft", FolderSide::Right);
    filters->addSpacing(12);
    const QString texts[] = {tr("Identical"), tr("Different"), tr("Only left"), tr("Only right")};
    const char *names[] = {"folderCompareShowSame", "folderCompareShowDifferent", "folderCompareShowLeftOnly",
                           "folderCompareShowRightOnly"};
    for (int f = 0; f < FolderCompareModel::FilterCount; ++f) {
        auto *button = new QToolButton(this);
        button->setObjectName(QLatin1String(names[f]));
        button->setText(texts[f]);
        button->setCheckable(true);
        button->setChecked(true);
        button->setAutoRaise(true);
        button->setToolTip(tr("Shows or hides these entries"));
        connect(button, &QToolButton::toggled, this, [this, f](bool on) {
            m_model->setShown(FolderCompareModel::Filter(f), on);
            expandDifferences();
        });
        m_filters[size_t(f)] = button;
        filters->addWidget(button);
    }
    m_contents->setObjectName(QStringLiteral("folderCompareContents"));
    m_contents->setChecked(true);
    m_contents->setToolTip(tr("Off: files of the same size and modification time count as identical (faster)"));
    filters->addSpacing(12);
    filters->addWidget(m_contents);
    filters->addStretch(1);
    m_summary->setObjectName(QStringLiteral("folderCompareSummary"));
    filters->addWidget(m_summary);
    layout->addLayout(filters);

    m_tree->setModel(m_model);
    m_tree->setUniformRowHeights(true);
    m_tree->setAlternatingRowColors(true);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(FolderCompareModel::Name, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(FolderCompareModel::Status, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(FolderCompareModel::Left, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(FolderCompareModel::Right, QHeaderView::ResizeToContents);
    connect(m_tree, &QTreeView::activated, this, &FolderComparePanel::activate);
    connect(m_tree->selectionModel(), &QItemSelectionModel::selectionChanged, this, &FolderComparePanel::updateCopyButtons);
    connect(m_model, &QAbstractItemModel::modelReset, this, &FolderComparePanel::updateCopyButtons);
    connect(m_tree, &QTreeView::customContextMenuRequested, this, &FolderComparePanel::showContextMenu);
    layout->addWidget(m_tree, 1);
    updateSummary();
}

FolderComparePanel::~FolderComparePanel()
{
    stop();
    if (m_task)
        m_task->finish();
}

void FolderComparePanel::setFolders(const QString &left, const QString &right)
{
    m_left->setText(QDir::toNativeSeparators(left));
    m_right->setText(QDir::toNativeSeparators(right));
}

QString FolderComparePanel::leftFolder() const
{
    const QString text = m_left->text().trimmed();
    return text.isEmpty() ? QString() : QDir::fromNativeSeparators(text);
}

QString FolderComparePanel::rightFolder() const
{
    const QString text = m_right->text().trimmed();
    return text.isEmpty() ? QString() : QDir::fromNativeSeparators(text);
}

void FolderComparePanel::focusFolders()
{
    (m_left->text().trimmed().isEmpty() || !m_right->text().trimmed().isEmpty() ? m_left : m_right)->setFocus();
}

QString FolderComparePanel::chooseFolder(const QString &start)
{
    return QFileDialog::getExistingDirectory(this, tr("Compare Folders"), start);
}

void FolderComparePanel::swapSides()
{
    const QString left = m_left->text();
    m_left->setText(m_right->text());
    m_right->setText(left);
    if (m_model->comparison())
        compare();
}

void FolderComparePanel::dropFolders(const QStringList &folders)
{
    if (folders.isEmpty())
        return;
    if (folders.size() >= 2)
        setFolders(folders[0], folders[1]);
    else if (leftFolder().isEmpty())
        m_left->setText(QDir::toNativeSeparators(folders[0]));
    else
        m_right->setText(QDir::toNativeSeparators(folders[0]));
    if (!leftFolder().isEmpty() && !rightFolder().isEmpty())
        compare();
    else
        focusFolders();
}

void FolderComparePanel::stop()
{
    if (m_cancel)
        *m_cancel = true;
    if (m_thread.joinable())
        m_thread.join(); // the scan checks the flag after every entry and block
    m_cancel.reset();
}

void FolderComparePanel::compare()
{
    const QString left = leftFolder();
    const QString right = rightFolder();
    if (left.isEmpty() || right.isEmpty()) {
        focusFolders();
        return;
    }
    run({});
}

void FolderComparePanel::run(std::function<void(const std::atomic_bool &, const FolderCompareProgress &)> first)
{
    const QString left = leftFolder();
    const QString right = rightFolder();
    stop();
    if (!first)
        m_lastCopy = {}; // its failures are shown until the next comparison
    const quint64 generation = ++m_generation;
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_cancel = cancel;
    m_running = true;
    if (m_progress && !m_task)
        m_task = m_progress->begin(first ? tr("Copying files...") : tr("Comparing folders..."));
    if (m_task)
        m_task->setRange(0);
    updateSummary();
    updateCopyButtons();
    FolderCompareOptions options;
    options.skipFolders = m_skipFolders;
    options.compareContents = m_contents->isChecked();
    m_thread = std::thread([this, left, right, options, cancel, generation, first = std::move(first)] {
        QElapsedTimer clock;
        clock.start();
        qint64 shown = -1000;
        const FolderCompareProgress progress = [&](qint64 done, qint64 total) {
            if (clock.elapsed() - shown < 100)
                return;
            shown = clock.elapsed();
            QMetaObject::invokeMethod(
                this,
                [this, done, total, generation] {
                    if (generation == m_generation && m_task) {
                        m_task->setRange(total);
                        m_task->setValue(done);
                    }
                },
                Qt::QueuedConnection);
        };
        if (first)
            first(*cancel, progress); // copying: even when cancelled, the folders are compared again
        if (*cancel && !first)
            return;
        auto result = std::make_shared<FolderComparison>(compareFolders(left, right, options, *cancel, progress));
        if (*cancel)
            return;
        // Queued to the GUI thread; the destructor joins this thread first, so `this` is alive here.
        QMetaObject::invokeMethod(
            this, [this, result, generation] { accept(result, generation); }, Qt::QueuedConnection);
    });
}

void FolderComparePanel::accept(std::shared_ptr<const FolderComparison> result, quint64 generation)
{
    if (generation != m_generation)
        return;
    if (m_thread.joinable())
        m_thread.join(); // it has finished: only the return is left
    m_cancel.reset();
    m_running = false;
    if (m_task)
        m_task->finish();
    m_model->setComparison(std::move(result));
    expandDifferences();
    updateSummary();
    emit finished();
}

void FolderComparePanel::expandDifferences()
{
    // Folders with differences are opened (not too many: a huge tree stays usable).
    const FolderComparison *comparison = m_model->comparison();
    if (!comparison)
        return;
    int budget = 400;
    std::function<void(const QModelIndex &)> walk = [&](const QModelIndex &parent) {
        for (int row = 0; row < m_model->rowCount(parent) && budget > 0; ++row) {
            const QModelIndex index = m_model->index(row, 0, parent);
            const FolderEntry &entry = comparison->entries[size_t(m_model->entryOf(index))];
            if (entry.folder && entry.status == FolderEntry::Status::Different) {
                m_tree->expand(index);
                --budget;
                walk(index);
            }
        }
    };
    walk({});
}

void FolderComparePanel::updateSummary()
{
    const FolderComparison *comparison = m_model->comparison();
    if (m_running) {
        m_summary->setText(tr("Comparing..."));
        return;
    }
    if (!comparison) {
        m_summary->setText(tr("Choose two folders, or drop them here"));
        return;
    }
    const int different = comparison->fileCount(FolderEntry::Status::Different) + comparison->fileCount(FolderEntry::Status::Error);
    const int left = comparison->fileCount(FolderEntry::Status::LeftOnly);
    const int right = comparison->fileCount(FolderEntry::Status::RightOnly);
    const int same = comparison->fileCount(FolderEntry::Status::Same);
    QString text = different + left + right == 0 ? tr("The folders are identical (%n file(s))", nullptr, same)
                                                 : tr("%1 identical, %2 different, %3 only left, %4 only right")
                                                       .arg(same)
                                                       .arg(different)
                                                       .arg(left)
                                                       .arg(right);
    if (!m_lastCopy.failed.isEmpty())
        text = tr("%n file(s) could not be copied", nullptr, int(m_lastCopy.failed.size())) + QStringLiteral(" · ") + text;
    m_summary->setText(text);
    m_summary->setToolTip(m_lastCopy.failed.join(QLatin1Char('\n')));
}

std::vector<int> FolderComparePanel::selectedEntries() const
{
    std::vector<int> entries;
    for (const QModelIndex &index : m_tree->selectionModel()->selectedRows(0))
        if (const int entry = m_model->entryOf(index); entry > 0)
            entries.push_back(entry);
    return entries;
}

void FolderComparePanel::updateCopyButtons()
{
    const FolderComparison *comparison = m_model->comparison();
    const std::vector<int> entries = comparison && !m_running ? selectedEntries() : std::vector<int>();
    const auto possible = [&](FolderSide from) {
        if (entries.empty())
            return false;
        const FolderCopyPlan plan = planFolderCopy(*comparison, entries, from);
        return !plan.files.empty() || !plan.folders.empty();
    };
    m_copyRight->setEnabled(possible(FolderSide::Left));
    m_copyLeft->setEnabled(possible(FolderSide::Right));
}

void FolderComparePanel::copySelection(FolderSide from)
{
    const FolderComparison *comparison = m_model->comparison();
    if (!comparison || m_running)
        return;
    const std::vector<int> entries = selectedEntries();
    const FolderCopyPlan plan = planFolderCopy(*comparison, entries, from);
    if (plan.files.empty() && plan.folders.empty())
        return;
    const QString target = QDir::toNativeSeparators(from == FolderSide::Left ? comparison->right : comparison->left);
    QString question = (from == FolderSide::Left ? tr("Copy %n file(s) from the left to the right?", nullptr, int(plan.files.size()))
                                                 : tr("Copy %n file(s) from the right to the left?", nullptr, int(plan.files.size())))
                     + QStringLiteral("\n\n") + tr("Into: %1").arg(target);
    if (plan.replaced > 0)
        question += QStringLiteral("\n\n") + tr("%n file(s) there will be replaced.", nullptr, plan.replaced);
    QMessageBox box(QMessageBox::Question, tr("Copy Files"), question, QMessageBox::NoButton, this);
    QPushButton *copy = box.addButton(tr("&Copy"), QMessageBox::AcceptRole);
    QPushButton *cancel = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(plan.replaced > 0 ? cancel : copy);
    box.exec();
    if (box.clickedButton() == copy)
        copyEntries(entries, from);
}

void FolderComparePanel::copyEntries(const std::vector<int> &entries, FolderSide from)
{
    const FolderComparison *comparison = m_model->comparison();
    if (!comparison)
        return;
    auto source = std::make_shared<FolderComparison>(*comparison); // the worker's own copy
    const FolderCopyPlan plan = planFolderCopy(*source, entries, from);
    m_lastCopy = {};
    run([this, source, plan, from](const std::atomic_bool &cancel, const FolderCompareProgress &progress) {
        FolderCopyResult result = copyFolderEntries(*source, plan, from, cancel, progress);
        QMetaObject::invokeMethod(
            this,
            [this, result] {
                m_lastCopy = result;
                if (!result.written.isEmpty())
                    emit filesWritten(result.written);
            },
            Qt::QueuedConnection);
    });
}

void FolderComparePanel::activate(const QModelIndex &index)
{
    const FolderComparison *comparison = m_model->comparison();
    const int entry = m_model->entryOf(index);
    if (!comparison || entry <= 0)
        return;
    const FolderEntry &e = comparison->entries[size_t(entry)];
    if (e.folder)
        return; // the tree opens and closes it
    if (e.inLeft && e.inRight)
        emit compareRequested(comparison->leftPath(entry), comparison->rightPath(entry));
    else
        emit openRequested({e.inLeft ? comparison->leftPath(entry) : comparison->rightPath(entry)});
}

void FolderComparePanel::showContextMenu(const QPoint &pos)
{
    const FolderComparison *comparison = m_model->comparison();
    const QModelIndex index = m_tree->indexAt(pos);
    const int entry = m_model->entryOf(index);
    if (!comparison || entry <= 0)
        return;
    const FolderEntry &e = comparison->entries[size_t(entry)];
    const QString left = comparison->leftPath(entry);
    const QString right = comparison->rightPath(entry);
    QMenu menu(this);
    if (e.folder) {
        if (e.inLeft && e.inRight) {
            QAction *only = menu.addAction(tr("Compare &These Folders"));
            connect(only, &QAction::triggered, this, [this, left, right] {
                setFolders(left, right);
                compare();
            });
        }
    } else {
        QAction *both = menu.addAction(tr("&Compare"));
        both->setEnabled(e.inLeft && e.inRight);
        connect(both, &QAction::triggered, this, [this, left, right] { emit compareRequested(left, right); });
        QAction *openLeft = menu.addAction(tr("Open &Left"));
        openLeft->setEnabled(e.inLeft);
        connect(openLeft, &QAction::triggered, this, [this, left] { emit openRequested({left}); });
        QAction *openRight = menu.addAction(tr("Open &Right"));
        openRight->setEnabled(e.inRight);
        connect(openRight, &QAction::triggered, this, [this, right] { emit openRequested({right}); });
    }
    menu.addSeparator();
    const std::vector<int> selected = selectedEntries();
    const auto copyAction = [&](const QString &text, const char *name, FolderSide from) {
        QAction *action = menu.addAction(text);
        action->setObjectName(QLatin1String(name));
        const FolderCopyPlan plan = planFolderCopy(*comparison, selected, from);
        action->setEnabled(!m_running && (!plan.files.empty() || !plan.folders.empty()));
        connect(action, &QAction::triggered, this, [this, from] { copySelection(from); });
    };
    copyAction(tr("Copy to the Ri&ght →"), "folderCompareMenuCopyRight", FolderSide::Left);
    copyAction(tr("← Copy to the L&eft"), "folderCompareMenuCopyLeft", FolderSide::Right);
    menu.addSeparator();
    QAction *copyLeft = menu.addAction(tr("Copy Left &Path"));
    copyLeft->setEnabled(e.inLeft);
    connect(copyLeft, &QAction::triggered, this, [left] { QApplication::clipboard()->setText(QDir::toNativeSeparators(left)); });
    QAction *copyRight = menu.addAction(tr("Copy Right P&ath"));
    copyRight->setEnabled(e.inRight);
    connect(copyRight, &QAction::triggered, this, [right] { QApplication::clipboard()->setText(QDir::toNativeSeparators(right)); });
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void FolderComparePanel::dragEnterEvent(QDragEnterEvent *event)
{
    if (!droppedFolders(event->mimeData()).isEmpty())
        event->acceptProposedAction();
}

void FolderComparePanel::dropEvent(QDropEvent *event)
{
    QStringList folders = droppedFolders(event->mimeData());
    if (folders.isEmpty())
        return;
    event->acceptProposedAction();
    if (folders.size() == 1) // one folder: the side it was dropped on
        (event->position().x() < width() / 2 ? m_left : m_right)->setText(QDir::toNativeSeparators(folders[0]));
    else
        setFolders(folders[0], folders[1]);
    if (!leftFolder().isEmpty() && !rightFolder().isEmpty())
        compare();
}

bool FolderComparePanel::eventFilter(QObject *watched, QEvent *event)
{
    auto *edit = qobject_cast<QLineEdit *>(watched);
    if (edit && (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove)) {
        auto *drag = static_cast<QDragMoveEvent *>(event);
        if (!droppedFolders(drag->mimeData()).isEmpty()) {
            drag->acceptProposedAction();
            return true;
        }
    } else if (edit && event->type() == QEvent::Drop) {
        auto *drop = static_cast<QDropEvent *>(event);
        const QStringList folders = droppedFolders(drop->mimeData());
        if (!folders.isEmpty()) {
            drop->acceptProposedAction();
            if (folders.size() >= 2)
                setFolders(folders[0], folders[1]);
            else
                edit->setText(QDir::toNativeSeparators(folders[0]));
            if (!leftFolder().isEmpty() && !rightFolder().isEmpty())
                compare();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace wplus
