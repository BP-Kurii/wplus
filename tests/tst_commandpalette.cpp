// View > Command Palette: matching, order, running a command, recently used first.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/CommandPalette.h"
#include "app/MainWindow.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;

class TestCommandPalette : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    QAction *action(const char *name) const { return m_window->findChild<QAction *>(QLatin1String(name)); }
    CommandPalette *palette() const { return m_window->findChild<CommandPalette *>(); }
    QString currentPath() const
    {
        const QTreeWidgetItem *item = palette()->list()->currentItem();
        return item ? item->text(0) : QString();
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

    void scores()
    {
        const QString sort = QStringLiteral("Edit › Line Operations › Sort Lines Ascending");
        QVERIFY(CommandPalette::score(sort, "sortLinesAscending", "sort asc") > 0);
        QVERIFY(CommandPalette::score(sort, "sortLinesAscending", "sla") > 0); // initials
        QVERIFY(CommandPalette::score(sort, "sortLinesAscending", "sort xyz") < 0);
        QCOMPARE(CommandPalette::score(sort, "sortLinesAscending", ""), 0);
        // German UI, English id: both are searched.
        const QString german = QStringLiteral("Bearbeiten › Zeilenoperationen › Zeilen aufsteigend sortieren");
        QVERIFY(CommandPalette::score(german, "sortLinesAscending", "zeilen sort") > 0);
        QVERIFY(CommandPalette::score(german, "sortLinesAscending", "sort lines") > 0);
        // The command's own name counts more than a menu's name; the start of a word more
        // than the middle.
        QVERIFY(CommandPalette::score("Edit › Copy", "copy", "copy")
                > CommandPalette::score("Copy Menu › Paste", "paste", "copy"));
        QVERIFY(CommandPalette::score("File › Open", "open", "op") > CommandPalette::score("File › Reopen", "reopen", "op"));
    }

    void runsACommandAndRemembersIt()
    {
        m_window->openFiles({test::writeFile(*m_dir, "a.txt", "b\na\n")});
        EditorView *view = m_window->currentEditor();
        view->setSelection(0, 0);
        action("commandPalette")->trigger();
        QVERIFY(palette() && palette()->isVisible());
        QCOMPARE(action("commandPalette")->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P));
        // Disabled commands are listed but cannot be chosen (nothing to undo yet).
        const QList<QTreeWidgetItem *> undo = palette()->list()->findItems("Undo", Qt::MatchContains);
        QVERIFY(!undo.isEmpty());
        QVERIFY(!(undo.first()->flags() & Qt::ItemIsEnabled));

        QTest::keyClicks(palette()->filterEdit(), "sort asc");
        QVERIFY2(currentPath().endsWith("Sort Lines Ascending"), qPrintable(currentPath()));
        QTest::keyClick(palette()->filterEdit(), Qt::Key_Return);
        QVERIFY(!palette()->isVisible());
        QTRY_COMPARE(view->document()->read(0, view->document()->size()), QByteArray("a\nb\n"));

        // Recently used first.
        action("commandPalette")->trigger();
        QVERIFY(palette()->filterEdit()->text().isEmpty());
        QVERIFY2(currentPath().endsWith("Sort Lines Ascending"), qPrintable(currentPath()));
        QTest::keyClick(palette()->filterEdit(), Qt::Key_Escape);
        QVERIFY(!palette()->isVisible());
        QCOMPARE(m_settings->storage().value("recent/commands").toStringList(), QStringList{"sortLinesAscending"});
    }

    void arrowKeysMoveTheChoice()
    {
        action("commandPalette")->trigger();
        QTest::keyClicks(palette()->filterEdit(), "zoom");
        const QString first = currentPath();
        QTest::keyClick(palette()->filterEdit(), Qt::Key_Down);
        QVERIFY(currentPath() != first);
        QTest::keyClick(palette()->filterEdit(), Qt::Key_Up);
        QCOMPARE(currentPath(), first);
        QTest::keyClick(palette()->filterEdit(), Qt::Key_Escape);
    }
};

QTEST_MAIN(TestCommandPalette)
#include "tst_commandpalette.moc"
