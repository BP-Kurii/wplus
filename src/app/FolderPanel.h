#pragma once

#include <functional>

#include <QModelIndex>
#include <QRegularExpression>
#include <QStringList>
#include <QWidget>

class QFileSystemModel;
class QLabel;
class QTreeView;

namespace wplus {

// View > Folder Tree: the files of one folder as a side panel, to open them quickly.
// Deliberately small (an editor, not an IDE): no project files, no index, no build or git; it
// only knows where a project starts (ProjectRoot).
// Made only when switched on; folders are read when they are expanded (QFileSystemModel reads
// on its own thread). Folders like .git or node_modules are hidden.
class FolderPanel : public QWidget
{
    Q_OBJECT

public:
    explicit FolderPanel(QWidget *parent = nullptr);

    void setRoot(const QString &folder); // empty: none chosen yet
    QString root() const { return m_root; }
    // Folder names that are not shown (the search's skip list); wildcards allowed.
    void setHiddenFolders(const QStringList &patterns);

    QTreeView *tree() const { return m_tree; }
    // The file or folder of the current item, or empty.
    QString currentPath() const;
    void chooseFolder(); // asks for a folder
    // The project folder of a path (MainWindow::projectFolderOf) and the current
    // document, for "Show the Project Folder" in the context menu.
    void setProjectFinder(std::function<QString(const QString &)> finder) { m_projectFinder = std::move(finder); }
    void setCurrentFile(std::function<QString()> currentFile) { m_currentFile = std::move(currentFile); }
    // The project of the current document (else its folder) as the root.
    void showCurrentProject();

signals:
    void openRequested(const QStringList &files);
    void findInFilesRequested(const QString &folder);
    void rootChanged(const QString &folder);

private:
    void activate(const QModelIndex &index);
    void showContextMenu(const QPoint &pos);
    QString pathAt(const QModelIndex &index) const;
    // Hides the hidden folders among the children of `parent` (rows first..last).
    void hideRows(const QModelIndex &parent, int first, int last);
    bool isHiddenName(const QString &name) const;

    QLabel *m_rootLabel;
    QTreeView *m_tree;
    QFileSystemModel *m_model = nullptr; // made with the first folder
    QString m_root;
    QList<QRegularExpression> m_hidden;
    std::function<QString(const QString &)> m_projectFinder;
    std::function<QString()> m_currentFile;
};

} // namespace wplus
