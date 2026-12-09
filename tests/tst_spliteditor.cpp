// View > Split Editor: a second editor on the same document, with its own caret;
// the window follows the half in use; hex mode, switching off and closing the tab.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/DocumentPage.h"
#include "app/MainWindow.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QLabel>
#include <QPointer>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

class TestSplitEditor : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    QAction *action(const char *name) const { return m_window->findChild<QAction *>(QLatin1String(name)); }
    QString position() const { return m_window->findChild<QLabel *>(QStringLiteral("positionLabel"))->text(); }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->show();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void twoEditorsOneDocument()
    {
        QByteArray text;
        for (int i = 0; i < 100; ++i)
            text += "{\"line\": " + QByteArray::number(i) + "}\n";
        m_window->openFiles({test::writeFile(*m_dir, "a.json", text)});
        EditorView *first = m_window->currentEditor();
        DocumentPage *page = m_window->currentPage();
        QVERIFY(!page->secondEditor());
        action("splitEditor")->trigger();
        EditorView *second = page->secondEditor();
        QVERIFY(second);
        QVERIFY(action("splitEditor")->isChecked());
        QCOMPARE(second->document(), first->document());
        QCOMPARE(second->format(), first->format()); // JSON in both halves
        QTRY_COMPARE(m_window->currentEditor(), second); // the new half has the focus

        // Own carets; the status bar follows the half in use.
        second->setSelection(first->document()->lineStart(80), first->document()->lineStart(80));
        QVERIFY(position().contains("81"));
        first->setFocus();
        QTRY_COMPARE(m_window->currentEditor(), first);
        QVERIFY(!position().contains("81"));

        // Edits in one half are in the other.
        second->setFocus();
        QTRY_COMPARE(m_window->currentEditor(), second);
        QTest::keyClicks(second, "X");
        QVERIFY(first->document()->read(first->document()->lineStart(80), 1) == "X");
        first->undo();
        QVERIFY(first->document()->read(first->document()->lineStart(80), 1) == "{");

        // Hex view: both halves give way to it, and come back.
        action("viewMode:hex")->trigger();
        QVERIFY(!second->isVisible());
        QVERIFY(!first->isVisible());
        action("viewMode:text")->trigger();
        QVERIFY(second->isVisible());
        QVERIFY(first->isVisible());

        // Off again: the second half goes, the first keeps the focus.
        QPointer<EditorView> gone(second);
        action("splitEditor")->trigger();
        QVERIFY(!gone);
        QVERIFY(!page->secondEditor());
        QVERIFY(!action("splitEditor")->isChecked());
        QCOMPARE(m_window->currentEditor(), first);
        QVERIFY(first->isVisible());
    }

    // Closing a split tab: the second half goes before the document's owner.
    void closingASplitTab()
    {
        m_window->openFiles({test::writeFile(*m_dir, "b.txt", "text\n")});
        action("splitEditor")->trigger();
        QVERIFY(m_window->currentPage()->secondEditor());
        action("close")->trigger();
        QVERIFY(!action("splitEditor")->isChecked());
    }

    // The action follows the tab: checked only where the editor is split.
    void followsTheTab()
    {
        m_window->openFiles({test::writeFile(*m_dir, "c.txt", "c\n"), test::writeFile(*m_dir, "d.txt", "d\n")});
        action("splitEditor")->trigger(); // d.txt
        QVERIFY(action("splitEditor")->isChecked());
        m_window->openFiles({m_dir->filePath("c.txt")}); // back to c.txt
        QVERIFY(!action("splitEditor")->isChecked());
        m_window->openFiles({m_dir->filePath("d.txt")});
        QVERIFY(action("splitEditor")->isChecked());
    }
};

QTEST_MAIN(TestSplitEditor)
#include "tst_spliteditor.moc"
