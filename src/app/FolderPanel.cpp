#include "FolderPanel.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileSystemModel>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QRegularExpression>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

namespace wplus {

FolderPanel::FolderPanel(QWidget *parent)
    : QWidget(parent)
    , m_rootLabel(new QLabel(this))
    , m_tree(new QTreeView(this))
{
    setObjectName(QStringLiteral("folderPanel"));
    auto *choose = new QToolButton(this);
    choose->setObjectName(QStringLiteral("chooseFolder"));
    choose->setText(tr("Open Folder..."));
    choose->setToolTip(tr("Choose the folder shown here"));
    connect(choose, &QToolButton::clicked, this, &FolderPanel::chooseFolder);
    m_rootLabel->setTextFormat(Qt::PlainText);
    m_rootLabel->setMinimumWidth(1); // long paths do not widen the dock
    auto *top = new QHBoxLayout;
    top->addWidget(m_rootLabel, 1);
    top->addWidget(choose);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->addLayout(top);
    layout->addWidget(m_tree);
    m_tree->setHeaderHidden(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeView::activated, this, &FolderPanel::activate);
    connect(m_tree, &QTreeView::customContextMenuRequested, this, &FolderPanel::showContextMenu);
    m_rootLabel->setText(tr("No folder open"));
}

void FolderPanel::setHiddenFolders(const QStringList &patterns)
{
    m_hidden.clear();
    for (const QString &pattern : patterns)
        m_hidden << QRegularExpression(QRegularExpression::wildcardToRegularExpression(pattern),
                                       QRegularExpression::CaseInsensitiveOption);
    // Again for every folder read so far.
    if (m_model && !m_root.isEmpty()) {
        std::function<void(const QModelIndex &)> walk = [&](const QModelIndex &parent) {
            const int rows = m_model->rowCount(parent);
            if (rows > 0)
                hideRows(parent, 0, rows - 1);
            for (int row = 0; row < rows; ++row) {
                const QModelIndex child = m_model->index(row, 0, parent);
                if (m_tree->isExpanded(child))
                    walk(child);
            }
        };
        walk(m_model->index(m_root));
    }
}

bool FolderPanel::isHiddenName(const QString &name) const
{
    return std::any_of(m_hidden.begin(), m_hidden.end(), [&](const QRegularExpression &p) { return p.match(name).hasMatch(); });
}

void FolderPanel::hideRows(const QModelIndex &parent, int first, int last)
{
    for (int row = first; row <= last; ++row) {
        const QModelIndex index = m_model->index(row, 0, parent);
        m_tree->setRowHidden(row, parent, m_model->isDir(index) && isHiddenName(m_model->fileName(index)));
    }
}

void FolderPanel::setRoot(const QString &folder)
{
    const QString root = folder.isEmpty() ? QString() : QDir(folder).absolutePath();
    if (root == m_root)
        return;
    m_root = root;
    if (root.isEmpty()) {
        m_tree->setModel(nullptr);
        m_rootLabel->setText(tr("No folder open"));
        emit rootChanged(root);
        return;
    }
    if (!m_model) {
        // Made with the first folder; it reads folders when they are expanded.
        m_model = new QFileSystemModel(this);
        m_model->setOption(QFileSystemModel::DontUseCustomDirectoryIcons);
        m_model->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
        m_tree->setModel(m_model);
        for (int column = 1; column < m_model->columnCount(); ++column)
            m_tree->hideColumn(column); // name only
        // Folders arrive while they are read: .git, node_modules ... are hidden as they come.
        connect(m_model, &QAbstractItemModel::rowsInserted, this, &FolderPanel::hideRows);
        connect(m_model, &QFileSystemModel::directoryLoaded, this, [this](const QString &path) {
            const QModelIndex parent = m_model->index(path);
            if (const int rows = m_model->rowCount(parent); rows > 0)
                hideRows(parent, 0, rows - 1);
        });
    }
    m_tree->setRootIndex(m_model->setRootPath(root));
    m_rootLabel->setText(QDir::toNativeSeparators(root));
    m_rootLabel->setToolTip(QDir::toNativeSeparators(root));
    emit rootChanged(root);
}

void FolderPanel::chooseFolder()
{
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Open Folder"), m_root);
    if (!folder.isEmpty())
        setRoot(folder);
}

QString FolderPanel::pathAt(const QModelIndex &index) const
{
    if (!m_model || !index.isValid())
        return {};
    return m_model->filePath(index);
}

QString FolderPanel::currentPath() const
{
    return pathAt(m_tree->currentIndex());
}

void FolderPanel::activate(const QModelIndex &index)
{
    const QString path = pathAt(index);
    if (!path.isEmpty() && QFileInfo(path).isFile())
        emit openRequested({path});
}

void FolderPanel::showCurrentProject()
{
    const QString file = m_currentFile ? m_currentFile() : QString();
    if (file.isEmpty())
        return;
    QString folder = m_projectFinder ? m_projectFinder(file) : QString();
    if (folder.isEmpty())
        folder = QFileInfo(file).absolutePath();
    setRoot(folder);
}

void FolderPanel::showContextMenu(const QPoint &pos)
{
    const QModelIndex index = m_tree->indexAt(pos);
    const QString path = index.isValid() ? pathAt(index) : m_root;
    if (path.isEmpty())
        return;
    const QFileInfo info(path);
    const QString folder = info.isDir() ? path : info.absolutePath();
    QMenu menu(this);
    if (info.isFile())
        menu.addAction(tr("&Open"), this, [this, path] { emit openRequested({path}); });
    menu.addAction(tr("&Find in Files..."), this, [this, folder] { emit findInFilesRequested(folder); });
    menu.addSeparator();
    menu.addAction(tr("Copy &Path"), this, [path] { QGuiApplication::clipboard()->setText(QDir::toNativeSeparators(path)); });
    menu.addAction(tr("Open in the File &Manager"), this,
                   [folder] { QDesktopServices::openUrl(QUrl::fromLocalFile(folder)); });
    if (info.isDir() && path != m_root)
        menu.addAction(tr("Show &Only This Folder"), this, [this, path] { setRoot(path); });
    // The project's top folder: of this item, of the current document.
    if (m_projectFinder) {
        const QString project = m_projectFinder(path);
        if (!project.isEmpty() && QDir::cleanPath(project) != QDir::cleanPath(m_root))
            menu.addAction(tr("Show the &Project Folder (%1)").arg(QFileInfo(project).fileName()), this,
                           [this, project] { setRoot(project); });
        const QString file = m_currentFile ? m_currentFile() : QString();
        if (!file.isEmpty()) {
            QString current = m_projectFinder(file);
            if (current.isEmpty())
                current = QFileInfo(file).absolutePath();
            if (QDir::cleanPath(current) != QDir::cleanPath(m_root) && current != project)
                menu.addAction(tr("Show the Current &Document's Project"), this, &FolderPanel::showCurrentProject);
        }
    }
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

} // namespace wplus
