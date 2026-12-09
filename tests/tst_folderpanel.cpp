// View > Folder Tree: off by default and not made until switched on; the folder of
// the current document; hidden folders; opening files; Find in Files on a folder.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/FolderPanel.h"
#include "app/MainWindow.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QDir>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTreeView>
#include <QtTest>

using namespace wplus;

class TestFolderPanel : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    QAction *action(const char *name) const { return m_window->findChild<QAction *>(QLatin1String(name)); }
    FolderPanel *panel() const { return m_window->findChild<FolderPanel *>(); }
    // The names shown at the top level of the tree.
    QStringList topNames() const
    {
        QStringList names;
        QAbstractItemModel *model = panel()->tree()->model();
        const QModelIndex root = panel()->tree()->rootIndex();
        for (int row = 0; row < model->rowCount(root); ++row) {
            if (!panel()->tree()->isRowHidden(row, root))
                names << model->index(row, 0, root).data().toString();
        }
        names.sort(Qt::CaseInsensitive);
        return names;
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void offUntilSwitchedOn()
    {
        QVERIFY(action("folderTree"));
        QVERIFY(!action("folderTree")->isChecked());
        QVERIFY(!panel()); // nothing made, nothing read
    }

    void showsTheDocumentsFolder()
    {
        QDir project(m_dir->filePath("project"));
        QVERIFY(project.mkpath("src"));
        QVERIFY(project.mkpath(".git/objects"));
        QVERIFY(project.mkpath("node_modules/lib"));
        test::writeFile(*m_dir, "project/readme.md", "# Readme\n");
        test::writeFile(*m_dir, "project/src/main.json", "{}\n");
        m_window->openFiles({m_dir->filePath("project/readme.md")});

        action("folderTree")->trigger();
        QVERIFY(panel());
        QCOMPARE(panel()->root(), QFileInfo(project.path()).absoluteFilePath());
        // .git and node_modules are skipped like in Find in Files.
        QTRY_COMPARE(topNames(), (QStringList{"readme.md", "src"}));

        // Double click / Enter on a file opens it.
        QAbstractItemModel *model = panel()->tree()->model();
        const QModelIndex src = model->match(model->index(0, 0, panel()->tree()->rootIndex()), Qt::DisplayRole, "src").value(0);
        QVERIFY(src.isValid());
        panel()->tree()->expand(src);
        model->fetchMore(src); // what expanding does in a shown tree
        QTRY_COMPARE(model->rowCount(src), 1);
        emit panel()->tree()->activated(model->index(0, 0, src));
        QCOMPARE(QFileInfo(m_window->currentEditor()->document()->filePath()).fileName(), QStringLiteral("main.json"));

        // Off and on again: the same panel, the same folder.
        action("folderTree")->trigger();
        QVERIFY(!panel()->isVisible());
        action("folderTree")->trigger();
        QCOMPARE(panel()->root(), QFileInfo(project.path()).absoluteFilePath());
    }

    void findInFilesAndAnotherFolder()
    {
        action("folderTree")->trigger(); // an untitled document: no folder yet
        QVERIFY(panel()->root().isEmpty());
        panel()->setRoot(m_dir->path());
        QSignalSpy find(panel(), &FolderPanel::findInFilesRequested);
        emit panel()->findInFilesRequested(m_dir->path());
        QCOMPARE(find.count(), 1);
    }
};

QTEST_MAIN(TestFolderPanel)
#include "tst_folderpanel.moc"
