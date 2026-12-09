// View > Folder Comparison: made only when used; two folders compared in the dock at
// the bottom; filters; double-click opens a compare tab or the file; folders dropped on the
// window are compared.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/ComparePage.h"
#include "app/FolderComparePanel.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QMimeData>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeView>
#include <QItemSelectionModel>
#include <QtTest>

using namespace wplus;

class TestFolderComparePanel : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    QString left() const { return m_dir->filePath("left"); }
    QString right() const { return m_dir->filePath("right"); }
    QAction *action(const char *name) const { return m_window->findChild<QAction *>(QLatin1String(name)); }
    FolderComparePanel *panel() const { return m_window->findChild<FolderComparePanel *>(); }

    static void put(const QString &path, const QByteArray &bytes)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(bytes);
    }

    // "name status" of every shown row, depth first, indented by level.
    QStringList rows(const QModelIndex &parent = {}, int depth = 0) const
    {
        QStringList result;
        FolderCompareModel *model = panel()->model();
        for (int row = 0; row < model->rowCount(parent); ++row) {
            const QModelIndex index = model->index(row, 0, parent);
            result << QString(depth * 2, QLatin1Char(' ')) + index.data().toString() + QLatin1Char(' ')
                          + model->index(row, FolderCompareModel::Status, parent).data().toString();
            result << rows(index, depth + 1);
        }
        return result;
    }

    QModelIndex rowNamed(const QString &name, const QModelIndex &parent = {}) const
    {
        FolderCompareModel *model = panel()->model();
        for (int row = 0; row < model->rowCount(parent); ++row) {
            const QModelIndex index = model->index(row, 0, parent);
            if (index.data().toString() == name)
                return index;
            if (const QModelIndex inside = rowNamed(name, index); inside.isValid())
                return inside;
        }
        return {};
    }

    void drop(const QStringList &folders, QWidget *target)
    {
        QMimeData data;
        QList<QUrl> urls;
        for (const QString &folder : folders)
            urls << QUrl::fromLocalFile(folder);
        data.setUrls(urls);
        QDragEnterEvent enter(QPoint(5, 5), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(target, &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent event(QPointF(5, 5), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(target, &event);
        QVERIFY(event.isAccepted());
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        put(left() + "/same.txt", "same\n");
        put(right() + "/same.txt", "same\n");
        put(left() + "/changed.txt", "one\n");
        put(right() + "/changed.txt", "two\n");
        put(left() + "/onlyLeft.txt", "l");
        put(right() + "/onlyRight.txt", "r");
        put(left() + "/equal/a.txt", "a");
        put(right() + "/equal/a.txt", "a");
        put(left() + "/.git/HEAD", "x"); // skipped like in Find in Files
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void madeOnlyWhenUsed()
    {
        QVERIFY(action("compareFolders"));
        QVERIFY(action("folderComparison"));
        QVERIFY(!action("folderComparison")->isChecked());
        QVERIFY(!panel());
        action("folderComparison")->setChecked(true);
        QVERIFY(panel());
        auto *dock = m_window->findChild<QDockWidget *>(QStringLiteral("folderCompareDock"));
        QVERIFY(dock && !dock->isHidden());
        QCOMPARE(m_window->dockWidgetArea(dock), Qt::BottomDockWidgetArea);
        action("folderComparison")->setChecked(false);
        QVERIFY(dock->isHidden());
    }

    void comparesAndFilters()
    {
        m_window->compareFolders(left(), right());
        QVERIFY(panel()->isRunning() || panel()->model()->comparison());
        QTRY_VERIFY(!panel()->isRunning() && panel()->model()->comparison());
        QCOMPARE(rows(), QStringList({"equal Identical", "  a.txt Identical", "changed.txt Different",
                                      "onlyLeft.txt Only left", "onlyRight.txt Only right", "same.txt Identical"}));
        // Identical entries hidden: the folder with only identical files goes too.
        panel()->filterButton(FolderCompareModel::ShowSame)->setChecked(false);
        QCOMPARE(rows(), QStringList({"changed.txt Different", "onlyLeft.txt Only left", "onlyRight.txt Only right"}));
        panel()->filterButton(FolderCompareModel::ShowLeftOnly)->setChecked(false);
        panel()->filterButton(FolderCompareModel::ShowRightOnly)->setChecked(false);
        QCOMPARE(rows(), QStringList({"changed.txt Different"}));
        panel()->filterButton(FolderCompareModel::ShowSame)->setChecked(true);
        // Swapped: what was only left is only right now.
        panel()->filterButton(FolderCompareModel::ShowLeftOnly)->setChecked(true);
        panel()->filterButton(FolderCompareModel::ShowRightOnly)->setChecked(true);
        panel()->swapSides();
        QTRY_VERIFY(!panel()->isRunning());
        QTRY_COMPARE(panel()->model()->index(rowNamed("onlyLeft.txt").row(), FolderCompareModel::Status).data().toString(),
                     QStringLiteral("Only right"));
    }

    void aDifferentFolderShowsItsDifferences()
    {
        put(right() + "/equal/b.txt", "new");
        m_window->compareFolders(left(), right());
        QTRY_VERIFY(!panel()->isRunning() && panel()->model()->comparison());
        const QModelIndex folder = rowNamed("equal");
        QCOMPARE(panel()->model()->index(folder.row(), FolderCompareModel::Status, folder.parent()).data().toString(),
                 QStringLiteral("1 difference(s)")); // the English plural comes from wplus_en.qm
        QVERIFY(panel()->tree()->isExpanded(folder)); // folders with differences are opened
    }

    void doubleClickOpensACompareTabOrTheFile()
    {
        m_window->compareFolders(left(), right());
        QTRY_VERIFY(!panel()->isRunning() && panel()->model()->comparison());
        emit panel()->tree()->activated(rowNamed("changed.txt"));
        QCOMPARE(m_window->findChildren<ComparePage *>().size(), 1);
        emit panel()->tree()->activated(rowNamed("onlyRight.txt"));
        QVERIFY(m_window->currentEditor());
        QCOMPARE(QFileInfo(m_window->currentEditor()->document()->filePath()), QFileInfo(right() + "/onlyRight.txt"));
        // An open file is compared as it is in its tab.
        emit panel()->tree()->activated(rowNamed("same.txt"));
        QCOMPARE(m_window->findChildren<ComparePage *>().size(), 2);
    }

    void foldersDroppedOnTheWindow()
    {
        drop({left(), right()}, m_window.get());
        QVERIFY(panel());
        QCOMPARE(QFileInfo(panel()->leftFolder()), QFileInfo(left()));
        QCOMPARE(QFileInfo(panel()->rightFolder()), QFileInfo(right()));
        QTRY_VERIFY(!panel()->isRunning() && panel()->model()->comparison());
        QVERIFY(rowNamed("changed.txt").isValid());
    }

    void oneFolderAfterTheOther()
    {
        action("folderComparison")->setChecked(true);
        panel()->setFolders(QString(), QString());
        drop({left()}, m_window.get());
        QCOMPARE(QFileInfo(panel()->leftFolder()), QFileInfo(left()));
        QVERIFY(panel()->rightFolder().isEmpty());
        QVERIFY(!panel()->model()->comparison());
        drop({right()}, m_window.get());
        QCOMPARE(QFileInfo(panel()->rightFolder()), QFileInfo(right()));
        QTRY_VERIFY(!panel()->isRunning() && panel()->model()->comparison());
    }

    // the selection copied to the other side, then compared again.
    void copiesTheSelection()
    {
        m_window->compareFolders(left(), right());
        QTRY_VERIFY(!panel()->isRunning() && panel()->model()->comparison());
        QToolButton *toRight = panel()->copyButton(FolderSide::Left);
        QToolButton *toLeft = panel()->copyButton(FolderSide::Right);
        QVERIFY(toRight && toLeft);
        QVERIFY(!toRight->isEnabled() && !toLeft->isEnabled()); // nothing selected
        QItemSelectionModel *selection = panel()->tree()->selectionModel();
        selection->select(rowNamed("onlyLeft.txt"), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        QVERIFY(toRight->isEnabled());
        QVERIFY(!toLeft->isEnabled()); // not on the right
        selection->select(rowNamed("changed.txt"), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        QVERIFY(toLeft->isEnabled());

        QSignalSpy written(panel(), &FolderComparePanel::filesWritten);
        panel()->copyEntries(panel()->selectedEntries(), FolderSide::Left);
        QVERIFY(panel()->isRunning());
        QVERIFY(!toRight->isEnabled());
        QTRY_VERIFY(!panel()->isRunning());
        QCOMPARE(written.size(), 1);
        QCOMPARE(written[0][0].toStringList().size(), 2);
        QVERIFY(panel()->lastCopy().failed.isEmpty());
        QCOMPARE(rows(), QStringList({"equal Identical", "  a.txt Identical", "changed.txt Identical",
                                      "onlyLeft.txt Identical", "onlyRight.txt Only right", "same.txt Identical"}));
        QFile copied(right() + "/changed.txt");
        QVERIFY(copied.open(QIODevice::ReadOnly));
        QCOMPARE(copied.readAll(), QByteArray("one\n"));
    }

    void closingWhileComparing()
    {
        for (int i = 0; i < 200; ++i)
            put(left() + QStringLiteral("/many/f%1.txt").arg(i), QByteArray(2000, 'x'));
        m_window->compareFolders(left(), left() + "/many");
        m_window.reset(); // joins the worker
    }
};

QTEST_MAIN(TestFolderComparePanel)
#include "tst_foldercomparepanel.moc"
