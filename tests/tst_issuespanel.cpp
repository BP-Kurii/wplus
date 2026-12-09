// View > Syntax Errors: off by default, the structure tree's errors as a list, a
// click selects the place, it follows the current tab, kept in the session.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/IssuesPanel.h"
#include "app/MainWindow.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"

#include <QDockWidget>
#include <QAction>
#include <QLabel>
#include <QTemporaryDir>
#include <QToolBar>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;

class TestIssuesPanel : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    QAction *action(const char *name) const { return m_window->findChild<QAction *>(QLatin1String(name)); }
    IssuesPanel *syntax() const { return m_window->findChild<IssuesPanel *>(QStringLiteral("syntaxIssuesPanel")); }
    void createWindow()
    {
        m_window.reset();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        createWindow();
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void offByDefaultAndOnTheToolbar()
    {
        for (const char *name : {"syntaxIssues", "spellingIssues"}) {
            QVERIFY2(action(name), name);
            QVERIFY(!action(name)->isChecked());
            bool onToolbar = false;
            for (QToolBar *bar : m_window->findChildren<QToolBar *>())
                onToolbar = onToolbar || bar->actions().contains(action(name));
            QVERIFY2(onToolbar, name);
        }
        QVERIFY(!m_window->findChild<IssuesPanel *>()); // nothing made
    }

    void listsTheSyntaxErrors()
    {
        const QByteArray broken = "{\n  \"a\": 1\n  \"b\": 2,\n}\n";
        m_window->openFiles({test::writeFile(*m_dir, "broken.json", broken)});
        EditorView *view = m_window->currentEditor();
        view->structure()->analyzeNow();
        action("syntaxIssues")->trigger();
        QVERIFY(syntax());
        QTRY_VERIFY(syntax()->tree()->topLevelItemCount() > 0);
        QTreeWidgetItem *first = syntax()->tree()->topLevelItem(0);
        QCOMPARE(first->text(1), QStringLiteral("Error"));
        emit syntax()->tree()->itemClicked(first, 0);
        QCOMPARE(view->caretPosition() >= 0, true);
        QCOMPARE(QString::number(view->document()->lineOfOffset(view->selectionStart()) + 1), first->text(0));

        // Another tab: the list follows; a valid file has no errors.
        m_window->openFiles({test::writeFile(*m_dir, "ok.json", "{\"a\": 1}\n")});
        m_window->currentEditor()->structure()->analyzeNow();
        QTRY_COMPARE(syntax()->tree()->topLevelItemCount(), 0);
        QTRY_COMPARE(syntax()->summary()->text(), QStringLiteral("No syntax errors"));

        // Hidden: no view, no work.
        action("syntaxIssues")->trigger();
        QCOMPARE(syntax()->view(), nullptr);
    }

    void notReopenedAtTheNextStart()
    {
        // Lists are opened when wanted: the next start shows none (the outline comes back).
        m_window->openFiles({test::writeFile(*m_dir, "a.json", "{}\n")});
        action("syntaxIssues")->trigger();
        action("spellingIssues")->trigger();
        action("outline")->trigger();
        QVERIFY(m_window->close());
        createWindow();
        m_window->restoreSession();
        QTRY_VERIFY(action("outline")->isChecked());
        QVERIFY(!action("syntaxIssues")->isChecked());
        QVERIFY(!action("spellingIssues")->isChecked());
        QVERIFY(!m_window->findChild<QDockWidget *>(QStringLiteral("syntaxIssuesDock")));
    }
};

QTEST_MAIN(TestIssuesPanel)
#include "tst_issuespanel.moc"
