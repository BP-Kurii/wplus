// The reading view (View > Reading View): rendered, not editable, no caret marks; a click
// follows links, a click on a checkbox toggles it; Help > User Manual shows the manual in a
// window of its own, always in the reading view.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/DocumentPage.h"
#include "app/HelpWindow.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include <QAction>
#include <QLineEdit>
#include <QTreeWidget>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

class TestReadingView : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    MainWindow &window()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.restoreSession = false;
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(900, 700);
        m_window->show();
        return *m_window;
    }

    static int caretX(EditorView *view, qint64 offset)
    {
        view->setSelection(offset, offset);
        return static_cast<QWidget *>(view)->inputMethodQuery(Qt::ImCursorRectangle).toRect().x();
    }

    static void waitForStructure(EditorView *view)
    {
        QTRY_VERIFY(view->structure()->tree() && !view->structure()->isPending());
    }

private slots:
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void nothingCanBeTypedAndMarkupStaysHidden()
    {
        MainWindow &w = window();
        w.openFiles({test::writeFile(*m_dir, "notes.md", "# Title\n\nSome *text* here.\n")});
        EditorView *view = w.currentEditor();
        waitForStructure(view);
        // Text view: the caret's line shows its "# ".
        const int shownInText = caretX(view, 2);
        QAction *reading = w.findChild<QAction *>(QStringLiteral("viewMode:reading"));
        QVERIFY(reading);
        reading->trigger();
        QCOMPARE(w.currentPage()->mode(), DocumentPage::Mode::Reading);
        QVERIFY(view->readingView());
        QVERIFY(view->document()->isReadOnly());
        QVERIFY(!view->document()->isWriteProtected()); // not the file's protection
        // Reading: the heading stays rendered with the caret in it.
        QVERIFY2(caretX(view, 2) < shownInText, "the '# ' is hidden");
        view->setFocus();
        QTest::keyClicks(view, "abc");
        QTest::keyClick(view, Qt::Key_Return);
        QTest::keyClick(view, Qt::Key_Backspace);
        QCOMPARE(view->document()->read(0, view->document()->size()), QByteArray("# Title\n\nSome *text* here.\n"));
        // The Format toolbar's commands are off: nothing can be formatted.
        QAction *bold = w.findChild<QAction *>(QStringLiteral("format:bold"));
        QVERIFY(bold);
        QTRY_VERIFY(!bold->isEnabled());
        // The settings the window gave stay as they were (the reading view only overrides them).
        QVERIFY(view->settings().highlightCurrentLine);
        // The shortcut switches back.
        reading->trigger();
        QCOMPARE(w.currentPage()->mode(), DocumentPage::Mode::Text);
        QVERIFY(!view->document()->isReadOnly());
        QTRY_VERIFY(bold->isEnabled());
    }

    void checkboxesStillToggle()
    {
        MainWindow &w = window();
        w.openFiles({test::writeFile(*m_dir, "tasks.md", "- [ ] open\n- [x] done\n\nend\n")});
        EditorView *view = w.currentEditor();
        waitForStructure(view);
        w.findChild<QAction *>(QStringLiteral("viewMode:reading"))->trigger();
        const QPoint box(view->gutterWidth() + 4 + 6, view->lineHeight() / 2);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, box);
        QCOMPARE(view->document()->read(0, 10), QByteArray("- [x] open"));
        QVERIFY(view->document()->isModified()); // can be saved
        QVERIFY(view->document()->isReadOnly());  // and still nothing else can be typed
    }

    void aClickFollowsALinkIntoTheReadingView()
    {
        MainWindow &w = window();
        const QString other = test::writeFile(*m_dir, "other.md", "# Other\n\ntext\n\n## Usage\n\nmore\n");
        w.openFiles({test::writeFile(*m_dir, "start.md", "See [usage](other.md#usage).\n")});
        EditorView *view = w.currentEditor();
        waitForStructure(view);
        w.findChild<QAction *>(QStringLiteral("viewMode:reading"))->trigger();
        // A plain click on the link text (no Ctrl).
        view->setSelection(6, 6); // in "usage"
        const QPoint point = static_cast<QWidget *>(view)->inputMethodQuery(Qt::ImCursorRectangle).toRect().center() + QPoint(2, 0);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, point);
        QTRY_COMPARE(QFileInfo(w.currentEditor()->document()->filePath()), QFileInfo(other));
        EditorView *opened = w.currentEditor();
        QCOMPARE(w.currentPage()->mode(), DocumentPage::Mode::Reading);
        QTRY_COMPARE(opened->caretPosition(), qint64(QByteArray("# Other\n\ntext\n\n").size())); // at "## Usage"
    }

    void keysScrollInsteadOfMovingACaret()
    {
        MainWindow &w = window();
        QByteArray text;
        for (int i = 0; i < 300; ++i)
            text += "Line " + QByteArray::number(i) + "\n\n";
        w.openFiles({test::writeFile(*m_dir, "long.md", text)});
        EditorView *view = w.currentEditor();
        waitForStructure(view);
        w.findChild<QAction *>(QStringLiteral("viewMode:reading"))->trigger();
        view->setFocus();
        QCOMPARE(view->firstVisibleLine(), 0);
        QTest::keyClick(view, Qt::Key_PageDown);
        QVERIFY(view->firstVisibleLine() > 5);
        QTest::keyClick(view, Qt::Key_Home);
        QCOMPARE(view->firstVisibleLine(), 0);
        QTest::keyClick(view, Qt::Key_Space);
        QVERIFY(view->firstVisibleLine() > 5);
        QTest::keyClick(view, Qt::Key_End);
        QVERIFY(view->firstVisibleLine() > 400);
    }

    void lineNumbersAreAChoice()
    {
        MainWindow &w = window();
        w.openFiles({test::writeFile(*m_dir, "page.md", "# Page\n\ntext\n")});
        EditorView *view = w.currentEditor();
        const int withNumbers = view->gutterWidth();
        w.findChild<QAction *>(QStringLiteral("viewMode:reading"))->trigger();
        QCOMPARE(view->gutterWidth(), withNumbers); // on by default
        QAction *toggle = w.findChild<QAction *>(QStringLiteral("toggleReadingLineNumbers"));
        QVERIFY(toggle && toggle->isChecked());
        toggle->trigger();
        QVERIFY(!m_settings->values().editor.readingLineNumbers);
        QVERIFY(view->gutterWidth() < withNumbers);
    }

    // Help > User Manual: a window of its own with the chapters on the left, links inside the
    // manual open in the same view, Back/Forward, and a search through every page.
    void theManualHasItsOwnWindow()
    {
        QTemporaryDir manualDir;
        const QString folder = manualDir.path();
        test::writeFile(manualDir, "README.md", "# Manual\n\n- [Second](second.md): more\n  - [Third](third.md)\n- [First](first.md)\n");
        // A page below another one: its breadcrumb names the chapter above.
        test::writeFile(manualDir, "third.md", "[Manual](README.md) › [Second](second.md) › Third\n\n# Third chapter\n\nText.\n");
        test::writeFile(manualDir, "first.md", "# First chapter\n\nText.\n\n## Setup\n\nThe word zebra.\n");
        test::writeFile(manualDir, "second.md",
                        "# Second chapter\n\nSee [setup](first.md#setup).\n\n## Usage\n\n```\n# not a heading\n```\n\nZebra again.\n");
        qputenv("WPLUS_MANUAL_DIR", folder.toUtf8());
        MainWindow &w = window();
        const int tabs = w.findChildren<EditorView *>().size();
        QAction *manual = w.findChild<QAction *>(QStringLiteral("userManual"));
        QVERIFY(manual);
        QCOMPARE(manual->shortcut(), QKeySequence(Qt::Key_F1));
        manual->trigger();
        HelpWindow *help = w.helpWindow();
        QVERIFY(help && help->isVisible());
        QCOMPARE(w.findChildren<EditorView *>().size(), tabs); // no tab in the main window
        EditorView *view = help->view();
        QCOMPARE(QFileInfo(help->currentPath()).fileName(), QStringLiteral("README.md"));
        QVERIFY(view->readingView());
        QVERIFY(view->document()->isWriteProtected());
        QCOMPARE(view->gutterWidth(), 16);
        // The chapters in the overview's order, with their headings; code blocks hold none.
        QTreeWidget *contents = help->contents();
        QCOMPARE(contents->topLevelItemCount(), 3);
        QCOMPARE(contents->topLevelItem(0)->text(0), QStringLiteral("Manual"));
        QCOMPARE(contents->topLevelItem(1)->text(0), QStringLiteral("Second chapter"));
        QCOMPARE(contents->topLevelItem(1)->childCount(), 2); // "Usage", then the page below it
        QCOMPARE(contents->topLevelItem(1)->child(1)->text(0), QStringLiteral("Third chapter"));
        QCOMPARE(contents->topLevelItem(2)->child(0)->text(0), QStringLiteral("Setup"));
        // A click in the contents opens the page in the same view.
        QTest::mouseClick(contents->viewport(), Qt::LeftButton, {},
                          contents->visualItemRect(contents->topLevelItem(1)).center());
        QCOMPARE(QFileInfo(help->currentPath()).fileName(), QStringLiteral("second.md"));
        // A link to another page with a heading: same window, at the heading.
        view = help->view();
        QTRY_VERIFY(view->structure()->tree() && !view->structure()->isPending());
        view->setSelection(26, 26); // in "setup"
        const QPoint point = static_cast<QWidget *>(view)->inputMethodQuery(Qt::ImCursorRectangle).toRect().center() + QPoint(2, 0);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, point);
        QCOMPARE(QFileInfo(help->currentPath()).fileName(), QStringLiteral("first.md"));
        QTRY_COMPARE(help->view()->caretPosition(), qint64(QByteArray("# First chapter\n\nText.\n\n").size()));
        QCOMPARE(w.findChildren<EditorView *>().size(), tabs);
        // Back and Forward.
        help->findChild<QAction *>(QStringLiteral("helpBack"))->trigger();
        QCOMPARE(QFileInfo(help->currentPath()).fileName(), QStringLiteral("second.md"));
        help->findChild<QAction *>(QStringLiteral("helpForward"))->trigger();
        QCOMPARE(QFileInfo(help->currentPath()).fileName(), QStringLiteral("first.md"));
        // The search goes through every page.
        const std::vector<HelpWindow::Hit> hits = help->search(QStringLiteral("ZEBRA"));
        QCOMPARE(hits.size(), size_t(2));
        help->searchField()->setText(QStringLiteral("zebra"));
        QTRY_COMPARE(help->results()->topLevelItemCount(), 2);
        QTreeWidgetItem *hit = help->results()->topLevelItem(0)->child(0); // in "Second chapter"
        QTest::mouseClick(help->results()->viewport(), Qt::LeftButton, {}, help->results()->visualItemRect(hit).center());
        QCOMPARE(QFileInfo(help->currentPath()).fileName(), QStringLiteral("second.md"));
        EditorView *shown = help->view();
        QCOMPARE(shown->document()->read(shown->selectionStart(), shown->selectionEnd() - shown->selectionStart()), QByteArray("Zebra"));
        help->searchField()->clear();
        QTRY_VERIFY(help->contents()->isVisible());
        help->close();
        qunsetenv("WPLUS_MANUAL_DIR");
    }

    // Writes the manual in its window to $WPLUS_SCREENSHOT (to look at by hand).
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("WPLUS_SCREENSHOT is not set");
        qputenv("WPLUS_MANUAL_DIR", QByteArray(WPLUS_SOURCE_DIR "/manual"));
        MainWindow &w = window();
        w.showManual();
        HelpWindow *help = w.helpWindow();
        help->showPage(QStringLiteral(WPLUS_SOURCE_DIR "/manual/forensics.md"));
        QTest::qWait(1500);
        QVERIFY(help->grab().save(target));
        help->close();
        qunsetenv("WPLUS_MANUAL_DIR");
    }
};

QTEST_MAIN(TestReadingView)
#include "tst_readingview.moc"
