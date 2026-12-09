// Bookmarks and highlights in the window: the gutter, the menus Search → Bookmarks
// and Edit → Highlight, bookmarked-line commands, "Bookmark Lines" in the Find dialog,
// drawing and the session.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/FindDialog.h"
#include "app/MainWindow.h"
#include "app/MarkActions.h"
#include "app/SearchController.h"
#include "core/Document.h"
#include "core/TextMarks.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QClipboard>
#include <QComboBox>
#include <QMenu>
#include <QPushButton>
#include <QSettings>
#include <QtTest>

using namespace wplus;

class TestBookmarks : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow()
    {
        m_window.reset();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(900, 500);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }
    EditorView *open(const QByteArray &text, const QString &name = QStringLiteral("a.txt"))
    {
        m_window->openFiles({test::writeFile(*m_dir, name, text)});
        return m_window->currentEditor();
    }
    QAction *action(const QString &name) const
    {
        auto *found = m_window->findChild<QAction *>(name);
        if (!found)
            qFatal("action %s not found", qPrintable(name));
        return found;
    }
    static TextMarks *marks(EditorView *view) { return view->document()->marks(); }
    static QByteArray text(EditorView *view) { return view->document()->read(0, view->document()->size()); }
    static std::vector<qint64> starts(std::initializer_list<qint64> values) { return values; }
    // Middle of the first row of a line in viewport coordinates (lines of plain text are one row high).
    static int rowY(EditorView *view, int line) { return view->rowHeightOfLine(0) * line + view->rowHeightOfLine(0) / 2; }

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void gutterClickTogglesBookmarks()
    {
        createWindow();
        EditorView *view = open("one\ntwo\nthree\nfour\n");
        const QRect area = view->bookmarkClickArea();
        QCOMPARE(area.width(), 14); // only the bookmark column: the line numbers select lines
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, QPoint(5, rowY(view, 2)));
        QCOMPARE(marks(view)->bookmarks(), starts({8})); // "three"
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, QPoint(5, rowY(view, 0)));
        QCOMPARE(marks(view)->bookmarks(), starts({0, 8}));
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, QPoint(5, rowY(view, 2)));
        QCOMPARE(marks(view)->bookmarks(), starts({0}));
        QCOMPARE(view->caretPosition(), 0); // a click in the bookmark column does not move the caret

        // The ribbon is drawn in the bookmark color.
        const QImage image = view->viewport()->grab().toImage();
        QCOMPARE(QColor(image.pixel(8, rowY(view, 0))), view->theme().bookmark);
        QVERIFY(QColor(image.pixel(8, rowY(view, 1))) != view->theme().bookmark);
    }

    // Like Notepad++ (2026-12-05): the line numbers and the change bar select whole lines;
    // dragging selects more, upwards too; Shift+click extends from the anchor.
    void lineNumbersSelectLines()
    {
        createWindow();
        EditorView *view = open("one\ntwo\nthree\nfour\n"); // lines start at 0, 4, 8, 14; end 19
        QWidget *viewport = view->viewport();
        const int x = view->bookmarkClickArea().right() + 6; // on the line number
        QTest::mouseClick(viewport, Qt::LeftButton, {}, QPoint(x, rowY(view, 1)));
        QCOMPARE(view->anchorPosition(), 4);
        QCOMPARE(view->caretPosition(), 8);
        QVERIFY(marks(view)->bookmarks().empty());

        QTest::mousePress(viewport, Qt::LeftButton, {}, QPoint(x, rowY(view, 1)));
        QTest::mouseMove(viewport, QPoint(x, rowY(view, 3)));
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, QPoint(x, rowY(view, 3)));
        QCOMPARE(view->anchorPosition(), 4);
        QCOMPARE(view->caretPosition(), 19);

        QTest::mousePress(viewport, Qt::LeftButton, {}, QPoint(x, rowY(view, 2)));
        QTest::mouseMove(viewport, QPoint(x, rowY(view, 0)));
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, QPoint(x, rowY(view, 0)));
        QCOMPARE(view->anchorPosition(), 14); // "three" stays selected
        QCOMPARE(view->caretPosition(), 0);

        view->setSelection(5, 5); // in "two"
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::ShiftModifier, QPoint(x, rowY(view, 2)));
        QCOMPARE(view->anchorPosition(), 5);
        QCOMPARE(view->caretPosition(), 14);

        // The change bar does the same.
        QTest::mouseClick(viewport, Qt::LeftButton, {}, QPoint(view->gutterWidth() - 4, rowY(view, 3)));
        QCOMPARE(view->anchorPosition(), 14);
        QCOMPARE(view->caretPosition(), 19);
    }

    void menuAndKeys()
    {
        createWindow();
        EditorView *view = open("alpha\nbeta\ngamma\ndelta\n");
        view->setSelection(7, 7); // in "beta"
        QTest::keyClick(view, Qt::Key_F2, Qt::ControlModifier);
        QCOMPARE(marks(view)->bookmarks(), starts({6}));
        view->setSelection(19, 19); // "delta"
        action("toggleBookmark")->trigger();
        QCOMPARE(marks(view)->bookmarks(), starts({6, 17}));
        view->setSelection(0, 0);
        QTest::keyClick(view, Qt::Key_F2);
        QCOMPARE(view->caretPosition(), 6);
        QTest::keyClick(view, Qt::Key_F2);
        QCOMPARE(view->caretPosition(), 17);
        QTest::keyClick(view, Qt::Key_F2); // wraps around
        QCOMPARE(view->caretPosition(), 6);
        QTest::keyClick(view, Qt::Key_F2, Qt::ShiftModifier);
        QCOMPARE(view->caretPosition(), 17);

        // The menu lists the bookmarks with their lines.
        auto *menu = m_window->findChild<QMenu *>("bookmarkMenu");
        emit menu->aboutToShow();
        QAction *entry = nullptr;
        for (QAction *a : menu->actions()) {
            if (a->text().contains(QStringLiteral("beta")))
                entry = a;
        }
        QVERIFY(entry);
        QVERIFY(entry->text().startsWith(QStringLiteral("Line 2")));
        entry->trigger();
        QCOMPARE(view->caretPosition(), 6);
        QVERIFY(action("copyBookmarkedLines")->isEnabled());

        action("clearBookmarks")->trigger();
        QVERIFY(marks(view)->bookmarks().empty());
        emit menu->aboutToShow();
        QVERIFY(!action("nextBookmark")->isEnabled()); // grey while the menu is open
        emit menu->aboutToHide();
        QVERIFY(action("nextBookmark")->isEnabled()); // the shortcut keeps working
    }

    void bookmarkedLineCommands()
    {
        createWindow();
        EditorView *view = open("a1\nb2\na3\nb4\na5");
        marks(view)->addBookmarks({0, 6, 12}); // the "a" lines
        action("copyBookmarkedLines")->trigger();
        QCOMPARE(QGuiApplication::clipboard()->text(),
                 QStringLiteral("a1\na3\na5") + QString::fromLatin1(view->document()->lineEndingBytes()));

        action("deleteBookmarkedLines")->trigger();
        QCOMPARE(text(view), QByteArray("b2\nb4\n"));
        QVERIFY(marks(view)->bookmarks().empty()); // they went with their lines
        view->undo(); // one step
        QCOMPARE(text(view), QByteArray("a1\nb2\na3\nb4\na5"));

        marks(view)->setBookmarks({0, 6, 12});
        action("deleteUnmarkedLines")->trigger();
        QCOMPARE(text(view), QByteArray("a1\na3\na5"));
        view->undo();

        marks(view)->setBookmarks({0, 6, 12});
        action("invertBookmarks")->trigger();
        QCOMPARE(marks(view)->bookmarks(), starts({3, 9}));

        action("cutBookmarkedLines")->trigger();
        QCOMPARE(text(view), QByteArray("a1\na3\na5"));
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("b2\nb4\n"));

        // Nothing is deleted from a read-only document.
        view->document()->setWriteProtected(true);
        marks(view)->setBookmarks({0});
        action("deleteBookmarkedLines")->trigger();
        QCOMPARE(text(view), QByteArray("a1\na3\na5"));
    }

    void highlighting()
    {
        createWindow();
        EditorView *view = open("alpha beta gamma beta\nbeta betamax\n");
        view->setSelection(6, 10); // "beta"
        QTest::keyClick(view, Qt::Key_2, Qt::AltModifier); // Color 2
        QCOMPARE(marks(view)->highlights().size(), size_t(1));
        QCOMPARE(marks(view)->highlights().front(), (TextHighlight{6, 10, 1}));

        // Drawn behind the text, in the color of its style.
        view->setSelection(0, 0);
        QTest::qWait(10);
        const QImage image = view->viewport()->grab().toImage();
        const int y = 1; // the top pixel row of the first line: no glyph reaches it
        const int x = int(view->gutterWidth() + 4 + view->fontMetrics().horizontalAdvance("alpha be"));
        QCOMPARE(QColor(image.pixel(x, y)), view->theme().highlight[1]);

        // All occurrences of the word at the caret (whole words: not "betamax").
        view->setSelection(23, 23); // in "beta" of line 2
        int found = -1;
        m_window->findChild<MarkActions *>()->highlightAllOccurrences(0, [&](int count) { found = count; });
        QTRY_COMPARE(found, 3);
        int style0 = 0;
        for (const TextHighlight &h : marks(view)->highlights())
            style0 += h.style == 0 ? 1 : 0;
        QCOMPARE(style0, 3);

        // A selection is searched exactly, inside words too.
        view->setSelection(22, 26); // "beta"
        found = -1;
        m_window->findChild<MarkActions *>()->highlightAllOccurrences(2, [&](int count) { found = count; });
        QTRY_COMPARE(found, 4);

        // Go to the next highlight: it gets selected.
        view->setSelection(0, 0);
        action("nextHighlight")->trigger();
        QCOMPARE(view->selectionStart(), 6);
        QCOMPARE(view->selectionEnd(), 10);

        action("removeHighlight:2")->trigger();
        QCOMPARE(marks(view)->highlights().size(), size_t(4)); // three of color 1 and "beta" in color 2
        action("removeAllHighlights")->trigger();
        QVERIFY(marks(view)->highlights().empty());

        // No highlight shortcut collides with another one (Alt+0 is "Fold All").
        // Except the pairs that are never enabled together (Alt+Left/Right).
        const QSet<QString> exclusive{"navigateBack|copyToLeft", "copyToLeft|navigateBack",
                                      "navigateForward|copyToRight", "copyToRight|navigateForward"};
        QHash<QKeySequence, QString> seen;
        for (QAction *a : m_window->findChildren<QAction *>()) {
            if (a->shortcut().isEmpty())
                continue;
            QVERIFY2(!seen.contains(a->shortcut()) || exclusive.contains(a->objectName() + "|" + seen.value(a->shortcut())),
                     qPrintable(a->objectName() + " / " + seen.value(a->shortcut())));
            seen.insert(a->shortcut(), a->objectName());
        }
    }

    void findDialogBookmarksLines()
    {
        createWindow();
        EditorView *view = open("error 1\nok\nerror 2\nok\nerror 3 error\n");
        m_window->search()->showFind();
        FindDialog *dialog = m_window->search()->dialog();
        dialog->findChild<QComboBox *>("findText")->setCurrentText("error");
        auto *button = dialog->findChild<QPushButton *>("bookmarkAll");
        QVERIFY(button && button->isVisible());
        button->click();
        QTRY_COMPARE(marks(view)->bookmarks(), starts({0, 11, 22}));
        dialog->close();
    }

    void sessionKeepsMarks()
    {
        createWindow();
        EditorView *view = open("one\ntwo\nthree\n");
        marks(view)->addBookmarks({5});
        marks(view)->addHighlight(8, 13, 3);
        m_window->saveSessionNow();
        createWindow();
        m_window->restoreSession();
        view = m_window->currentEditor();
        QVERIFY(view);
        QCOMPARE(marks(view)->bookmarks(), starts({4}));
        QCOMPARE(marks(view)->highlights().size(), size_t(1));
        QCOMPARE(marks(view)->highlights().front(), (TextHighlight{8, 13, 3}));
    }

    // A picture for looking at it: WPLUS_SCREENSHOT=<file.png>.
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("set WPLUS_SCREENSHOT=<file.png>");
        createWindow();
        QByteArray content;
        for (int i = 1; i <= 30; ++i)
            content += "Line " + QByteArray::number(i) + (i % 4 == 0 ? " ERROR connection lost" : " INFO all good") + "\n";
        EditorView *view = open(content, QStringLiteral("app.log"));
        marks(view)->addBookmarks({0, view->document()->lineStart(3), view->document()->lineStart(9)});
        view->setSelection(view->document()->lineStart(3) + 7, view->document()->lineStart(3) + 12); // "ERROR"
        int found = -1;
        m_window->findChild<MarkActions *>()->highlightAllOccurrences(1, [&](int count) { found = count; });
        QTRY_VERIFY(found > 0);
        marks(view)->addHighlight(view->document()->lineStart(5) + 9, view->document()->lineStart(5) + 17, 2);
        marks(view)->addHighlight(view->document()->lineStart(6) + 0, view->document()->lineStart(6) + 6, 0);
        marks(view)->addHighlight(view->document()->lineStart(7) + 9, view->document()->lineStart(7) + 12, 3);
        marks(view)->addHighlight(view->document()->lineStart(8) + 13, view->document()->lineStart(8) + 17, 4);
        view->setSelection(0, 0);
        QTest::qWait(100);
        QVERIFY(m_window->grab().save(target));
    }
};

QTEST_MAIN(TestBookmarks)
#include "tst_bookmarks.moc"
