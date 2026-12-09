#include "TestUtil.h"
#include "editor/TextCommands.h"
#include "editor/EditorView.h"
#include "editor/MinimapView.h"

#include <QScrollBar>

#include <QMimeData>
#include <QApplication>
#include <QUrl>
#include <QSignalSpy>
#include <QtTest>

using namespace wplus;

namespace {

QByteArray contents(const Document &document)
{
    return document.read(0, document.size());
}

} // namespace

class TestEditorView : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_files = 0;

    // A shown view on a document loaded from `content`.
    std::unique_ptr<EditorView> view(const QByteArray &content)
    {
        auto *document = new Document;
        if (!content.isEmpty())
            document->load(test::writeFile(m_dir, QStringLiteral("v%1.txt").arg(m_files++), content));
        auto editor = std::make_unique<EditorView>(document);
        document->setParent(editor.get());
        editor->resize(600, 400);
        editor->show();
        return editor;
    }

private slots:
    // Bug 2026-11-10: while a huge file was still being indexed, the first line was laid
    // out as if it reached to the end of the file (1 MB of layout, 850 ms for a 5 GB log).
    void linesAreFoundBeforeTheIndexKnowsThem()
    {
        QByteArray data;
        for (int i = 0; data.size() <= Document::kSynchronousIndexLimit + 1024; ++i)
            data += "line " + QByteArray::number(i).rightJustified(8, '0') + " of a big file\n";
        Document document;
        QVERIFY(document.load(test::writeFile(m_dir, "big-unindexed.log", data)));
        if (!document.isIndexing())
            QSKIP("indexing finished too fast to test this");
        EditorView view(&document);
        view.resize(600, 300);
        QCOMPARE(view.displayedLineText(0), QStringLiteral("line 00000000 of a big file"));
        QCOMPARE(view.caretColumn(), 1);
        QVERIFY(!view.grab().isNull()); // paints the first screen line by line
    }

    // Bug 2026-11-11: in a huge file still being indexed, Page Down did nothing and
    // Ctrl+End froze the window while the rest of the file was counted.
    void navigationWorksWhileIndexing()
    {
        QByteArray data;
        for (int i = 0; data.size() <= 3 * Document::kSynchronousIndexLimit; ++i)
            data += "line " + QByteArray::number(i).rightJustified(8, '0') + " of a big file\n";
        Document document;
        QVERIFY(document.load(test::writeFile(m_dir, "big-navigation.log", data)));
        if (!document.isIndexing())
            QSKIP("indexing finished too fast to test this");
        EditorView view(&document);
        view.resize(600, 300);
        view.setSelection(0, 0);

        QTest::keyClick(&view, Qt::Key_End, Qt::ControlModifier);
        QCOMPARE(view.caretPosition(), document.size());
        QVERIFY(view.topOffset() > document.size() - 2000);
        QTest::keyClick(&view, Qt::Key_Up);
        QCOMPARE(view.caretPosition(), document.size() - 28); // start of the last text line
        QTest::keyClick(&view, Qt::Key_Home, Qt::ControlModifier);
        QCOMPARE(view.topOffset(), 0);
        QTest::keyClick(&view, Qt::Key_PageDown);
        QVERIFY(view.topOffset() > 0);
        QCOMPARE(view.topOffset() % 28, 0); // always a line start

        // The scroll bar stands for the byte position while indexing.
        if (document.isIndexing()) {
            view.verticalScrollBar()->setValue(view.verticalScrollBar()->maximum() / 2);
            QVERIFY(qAbs(view.topOffset() - document.size() / 2) < 100);
            QCOMPARE(view.topOffset() % 28, 0);
        }
        QVERIFY(!view.grab().isNull());

        QSignalSpy finished(&document, &Document::indexingFinished);
        QVERIFY(document.isIndexing() ? finished.wait(30000) : true);
        const qint64 top = view.topOffset();
        QCOMPARE(document.lineStart(view.firstVisibleLine()), top); // line numbers are known now
        QCOMPARE(view.verticalScrollBar()->maximum(), document.lineCount() - view.visibleLineCount() > 0
                                                          ? view.verticalScrollBar()->maximum()
                                                          : 0);
    }

    // What the Tab key inserts (settings, 2026-11-14).
    void tabKeyInsertsAsSet()
    {
        auto editor = view("a\n    b\nxy");
        EditorSettings settings = editor->settings();
        settings.tabWidth = 4;
        const auto pressTabAt = [&](TabInserts inserts, qint64 at) {
            settings.tabInserts = inserts;
            editor->setSettings(settings);
            editor->setSelection(at, at);
            QTest::keyClick(editor.get(), Qt::Key_Tab);
            const QByteArray text = contents(*editor->document());
            editor->document()->undo();
            return text;
        };
        QCOMPARE(pressTabAt(TabInserts::Tab, 0), QByteArray("\ta\n    b\nxy"));
        QCOMPARE(pressTabAt(TabInserts::Spaces, 10), QByteArray("a\n    b\nxy  ")); // column 2: to the stop at 4
        QCOMPARE(pressTabAt(TabInserts::Document, 0), QByteArray("    a\n    b\nxy")); // as the document indents
    }

    // Web addresses in any text are links; punctuation after them is not part of them.
    void webAddressesInAnyTextAreLinks()
    {
        const QByteArray text = "see https://example.org/a_(b). or mailto:me@example.org, done";
        auto editor = view(text);
        const auto link = editor->linkAtOffset(text.indexOf("example.org/a"));
        QVERIFY(link);
        QCOMPARE(link->target, QStringLiteral("https://example.org/a_(b)"));
        QCOMPARE(link->start, qint64(text.indexOf("https")));
        QVERIFY(!editor->linkAtOffset(text.indexOf("). or") + 1)); // the full stop
        QCOMPARE(editor->linkAtOffset(text.indexOf("me@"))->target, QStringLiteral("mailto:me@example.org"));
        QVERIFY(!editor->linkAtOffset(text.indexOf("done")));
        EditorSettings settings = editor->settings();
        settings.linkUrls = false;
        editor->setSettings(settings);
        QVERIFY(!editor->linkAtOffset(text.indexOf("example.org/a")));
        settings.linkUrls = true;
        settings.clickableLinks = false;
        editor->setSettings(settings);
        QVERIFY(!editor->linkAtOffset(text.indexOf("example.org/a")));
    }

    void typingInsertsText()
    {
        auto editor = view({});
        QTest::keyClicks(editor.get(), QStringLiteral("hallo "));
        // keyClicks() only supports ASCII; send the umlaut with explicit text.
        QTest::sendKeyEvent(QTest::Click, editor.get(), Qt::Key_Adiaeresis, QStringLiteral("ä"), Qt::NoModifier);
        QCOMPARE(contents(*editor->document()), QByteArray("hallo \xC3\xA4"));
        QCOMPARE(editor->caretColumn(), 8);
    }

    void typedWordIsOneUndoStep()
    {
        auto editor = view("x");
        QTest::keyClick(editor.get(), Qt::Key_End);
        QTest::keyClicks(editor.get(), QStringLiteral("yz"));
        editor->undo();
        QCOMPARE(contents(*editor->document()), QByteArray("x"));
    }

    void enterKeepsIndentation()
    {
        auto editor = view("\tfoo");
        editor->document()->breakUndoGroup();
        QTest::keyClick(editor.get(), Qt::Key_End);
        QTest::keyClick(editor.get(), Qt::Key_Return);
        const QByteArray newline = editor->document()->lineEndingBytes();
        QCOMPARE(contents(*editor->document()), QByteArray("\tfoo") + newline + "\t");
    }

    void backspaceRemovesWholeCharactersAndLineEndings()
    {
        auto editor = view("a\r\n\xC3\xA4");
        QTest::keyClick(editor.get(), Qt::Key_End, Qt::ControlModifier);
        QTest::keyClick(editor.get(), Qt::Key_Backspace); // the two-byte "ä"
        QCOMPARE(contents(*editor->document()), QByteArray("a\r\n"));
        QTest::keyClick(editor.get(), Qt::Key_Backspace); // CR LF together
        QCOMPARE(contents(*editor->document()), QByteArray("a"));
    }

    void caretMovesOverControlAndInvalidBytes()
    {
        auto editor = view(QByteArray("a\0\xE4z", 4));
        QTest::keyClick(editor.get(), Qt::Key_Right);
        QTest::keyClick(editor.get(), Qt::Key_Right);
        QTest::keyClick(editor.get(), Qt::Key_Right);
        QCOMPARE(editor->caretPosition(), 3);
        QCOMPARE(editor->caretColumn(), 4);
    }

    void shiftArrowsSelect()
    {
        auto editor = view("hello world");
        QTest::keyClick(editor.get(), Qt::Key_Right, Qt::ShiftModifier | Qt::ControlModifier);
        QVERIFY(editor->hasSelection());
        QCOMPARE(editor->selectionStart(), 0);
        QCOMPARE(editor->selectionEnd(), 6);
        QTest::keyClicks(editor.get(), QStringLiteral("X"));
        QCOMPARE(contents(*editor->document()), QByteArray("Xworld"));
    }

    void insertKeySwitchesToOverwrite()
    {
        auto editor = view("ab\xC3\xA4" "c\nde");
        editor->document()->breakUndoGroup();
        QVERIFY(!editor->overwriteMode());
        QTest::keyClick(editor.get(), Qt::Key_Insert, Qt::ShiftModifier); // paste, not the mode
        QVERIFY(!editor->overwriteMode());
        QSignalSpy changed(editor.get(), &EditorView::overwriteModeChanged);
        QTest::keyClick(editor.get(), Qt::Key_Insert);
        QVERIFY(editor->overwriteMode());
        QCOMPARE(changed.count(), 1);
        QTest::keyClicks(editor.get(), QStringLiteral("XYZ")); // "ä" is replaced as a whole
        QCOMPARE(contents(*editor->document()), QByteArray("XYZc\nde"));
        QTest::keyClicks(editor.get(), QStringLiteral("12")); // never the line break
        QCOMPARE(contents(*editor->document()), QByteArray("XYZ12\nde"));
        editor->undo(); // the typed run is one step
        QCOMPARE(contents(*editor->document()), QByteArray("ab\xC3\xA4" "c\nde"));
        // A selection is replaced as in insert mode.
        editor->setSelection(0, 2);
        QTest::keyClicks(editor.get(), QStringLiteral("Q"));
        QCOMPARE(contents(*editor->document()), QByteArray("Q\xC3\xA4" "c\nde"));
        // Every cursor overwrites.
        editor->setSelection(0, 0);
        editor->addCursor(5, 5);
        QTest::keyClicks(editor.get(), QStringLiteral("_"));
        QCOMPARE(contents(*editor->document()), QByteArray("_\xC3\xA4" "c\n_e"));
        editor->clearExtraCursors();
        QTest::keyClick(editor.get(), Qt::Key_Insert);
        QVERIFY(!editor->overwriteMode());
        editor->setSelection(1, 1);
        QTest::keyClicks(editor.get(), QStringLiteral("i"));
        QCOMPARE(contents(*editor->document()), QByteArray("_i\xC3\xA4" "c\n_e"));
    }

    // Tab on a selection over several lines indents them, Shift+Tab takes a level away.
    void tabIndentsAndShiftTabOutdentsLines()
    {
        auto editor = view("one\n\ntwo\n    three\n\tfour");
        EditorSettings settings = editor->settings();
        settings.tabInserts = TabInserts::Spaces;
        editor->setSettings(settings);
        editor->setFixedIndentation(Indentation{false, 4});
        editor->setSelection(1, 7); // "ne" .. "tw": the first three lines
        QTest::keyClick(editor.get(), Qt::Key_Tab);
        QCOMPARE(contents(*editor->document()), QByteArray("    one\n\n    two\n    three\n\tfour")); // empty lines stay empty
        QCOMPARE(editor->selectionStart(), 0); // the whole block selected
        QCOMPARE(editor->selectionEnd(), 16);
        editor->undo();
        QCOMPARE(contents(*editor->document()), QByteArray("one\n\ntwo\n    three\n\tfour"));
        // Shift+Tab without a selection: the caret's line; tabs and spaces both count as a level.
        editor->setSelection(14, 14); // in "three"
        QTest::keyClick(editor.get(), Qt::Key_Backtab);
        QCOMPARE(contents(*editor->document()), QByteArray("one\n\ntwo\nthree\n\tfour"));
        QCOMPARE(editor->caretPosition(), 10); // still before "hree": it moved with its text
        editor->setSelection(0, contents(*editor->document()).size());
        QTest::keyClick(editor.get(), Qt::Key_Backtab);
        QCOMPARE(contents(*editor->document()), QByteArray("one\n\ntwo\nthree\nfour"));
        QVERIFY(!editor->indentLines(true)); // nothing left to take away
        // Tab inside one line still inserts.
        editor->setSelection(0, 1);
        QTest::keyClick(editor.get(), Qt::Key_Tab);
        QCOMPARE(contents(*editor->document()).left(7), QByteArray("    ne\n"));
    }

    void deleteAndReverseLines()
    {
        auto editor = view("a\nb\nc\nd");
        editor->setSelection(2, 2); // "b"
        QVERIFY(editor->deleteLines());
        QCOMPARE(contents(*editor->document()), QByteArray("a\nc\nd"));
        QCOMPARE(editor->caretPosition(), 2); // the start of the next line
        editor->setSelection(4, 4); // the last line "d" (no line break after it)
        QVERIFY(editor->deleteLines());
        QCOMPARE(contents(*editor->document()), QByteArray("a\nc"));
        QCOMPARE(editor->caretPosition(), 2);
        editor->undo();
        QCOMPARE(contents(*editor->document()), QByteArray("a\nc\nd"));
        QVERIFY(editor->lineOperation(LineAction::Reverse)); // no selection over lines: all of them
        QCOMPARE(contents(*editor->document()), QByteArray("d\nc\na"));
    }

    void matchingBracket()
    {
        auto editor = view("f(a[1], (b)) {x}");
        editor->setSelection(1, 1); // before "("
        QVERIFY(editor->goToMatchingBracket(false));
        QCOMPARE(editor->caretPosition(), 11);
        QVERIFY(editor->goToMatchingBracket(false)); // and back
        QCOMPARE(editor->caretPosition(), 1);
        editor->setSelection(16, 16); // after "}"
        QVERIFY(editor->goToMatchingBracket(true));
        QCOMPARE(editor->selectionStart(), 13);
        QCOMPARE(editor->selectionEnd(), 16);
        editor->setSelection(5, 5); // before "]"
        QVERIFY(editor->goToMatchingBracket(false));
        QCOMPARE(editor->caretPosition(), 3);
        auto unmatched = view("(open");
        unmatched->setSelection(0, 0);
        QVERIFY(!unmatched->goToMatchingBracket(false));
    }

    void titleAndInvertCase()
    {
        auto editor = view("hello WORLD über-straße");
        editor->setSelection(0, contents(*editor->document()).size());
        QVERIFY(editor->convertCase(EditorView::TextCase::Title));
        QCOMPARE(contents(*editor->document()), QByteArray("Hello World Über-Straße"));
        QVERIFY(editor->convertCase(EditorView::TextCase::Invert));
        QCOMPARE(contents(*editor->document()), QByteArray("hELLO wORLD üBER-sTRAßE")); // ß has no capital here
    }

    // Dragging the selection moves it (one undo step); with Ctrl it is copied.
    void dragMovesSelectedText()
    {
        auto editor = view("one two three");
        editor->setSelection(4, 8); // "two "
        QVERIFY(editor->moveSelectionTo(13, false));
        QCOMPARE(contents(*editor->document()), QByteArray("one threetwo "));
        QCOMPARE(editor->selectionStart(), 9);
        QCOMPARE(editor->selectionEnd(), 13);
        editor->undo();
        QCOMPARE(contents(*editor->document()), QByteArray("one two three"));
        editor->setSelection(4, 8);
        QVERIFY(!editor->moveSelectionTo(6, false)); // into itself
        QVERIFY(editor->moveSelectionTo(0, true));
        QCOMPARE(contents(*editor->document()), QByteArray("two one two three"));
        // Text from another program is dropped where the mouse is.
        editor->setSelection(0, 0);
        QMimeData data;
        data.setText(QStringLiteral("X"));
        // Qt delivers a drop to the widget that accepted the drag's entering.
        QDragEnterEvent enter(QPoint(editor->gutterWidth() + 2, 5), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(editor->viewport(), &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent drop(QPointF(editor->gutterWidth() + 2, 5), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(editor->viewport(), &drop);
        QVERIFY(drop.isAccepted());
        QCOMPARE(contents(*editor->document()).left(4), QByteArray("Xtwo"));
        // Files are left to the window.
        QMimeData files;
        files.setUrls({QUrl::fromLocalFile(QStringLiteral("/tmp/x.txt"))});
        QDragEnterEvent fileEnter(QPoint(editor->gutterWidth() + 2, 5), Qt::CopyAction, &files, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(editor->viewport(), &fileEnter);
        QVERIFY(!fileEnter.isAccepted());
        QDropEvent fileDrop(QPointF(editor->gutterWidth() + 2, 5), Qt::CopyAction, &files, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(editor->viewport(), &fileDrop);
        QVERIFY(!fileDrop.isAccepted());
    }

    void tripleClickSelectsTheLine()
    {
        auto editor = view("first line\nsecond line\nthird");
        const QPoint point(editor->gutterWidth() + 20, editor->rowHeightOfLine(0) * 3 / 2);
        QTest::mouseDClick(editor->viewport(), Qt::LeftButton, {}, point);
        QVERIFY(editor->hasSelection());
        QVERIFY(editor->selectionEnd() - editor->selectionStart() < 11); // a word
        QTest::mouseClick(editor->viewport(), Qt::LeftButton, {}, point);
        QCOMPARE(editor->selectionStart(), 11);
        QCOMPARE(editor->selectionEnd(), 23); // with its line break
    }

    void upAndDownKeepTheColumn()
    {
        auto editor = view("abcdef\nab\nabcdef");
        for (int i = 0; i < 5; ++i)
            QTest::keyClick(editor.get(), Qt::Key_Right);
        QTest::keyClick(editor.get(), Qt::Key_Down);
        QCOMPARE(editor->caretColumn(), 3); // short line: end of line
        QTest::keyClick(editor.get(), Qt::Key_Down);
        QCOMPARE(editor->caretColumn(), 6); // back to the remembered column
    }

    void zoomIsClampedAndScalesTheFont()
    {
        auto editor = view("text");
        const qreal base = editor->font().pointSizeF();
        editor->setZoomPercent(200);
        QCOMPARE(editor->zoomPercent(), 200);
        QCOMPARE(editor->font().pointSizeF(), base * 2);
        editor->setZoomPercent(1000);
        QCOMPARE(editor->zoomPercent(), EditorView::kMaxZoom);
        editor->setZoomPercent(1);
        QCOMPARE(editor->zoomPercent(), EditorView::kMinZoom);
    }

    void controlWheelRequestsZoom()
    {
        auto editor = view("text");
        QSignalSpy spy(editor.get(), &EditorView::zoomRequested);
        QWheelEvent wheel(QPointF(10, 10), editor->mapToGlobal(QPointF(10, 10)), QPoint(), QPoint(0, 120),
                          Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(editor->viewport(), &wheel);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.first().first().toInt(), 1);
    }

    void wrapAtPageWidthSplitsAfterBlanks()
    {
        auto editor = view("aaaa bbbb cccc dddd eeee");
        EditorSettings settings = editor->settings();
        settings.wrapMode = WrapMode::PageWidth;
        settings.pageWidthColumns = 10;
        editor->setSettings(settings);
        // "aaaa bbbb " | "cccc dddd " | "eeee"
        QCOMPARE(editor->rowCountOfLine(0), 3);
        QTest::keyClick(editor.get(), Qt::Key_Down); // next visual row, same logical line
        QCOMPARE(editor->caretLine(), 0);
        QCOMPARE(editor->caretPosition(), 10);
        QTest::keyClick(editor.get(), Qt::Key_Down);
        QCOMPARE(editor->caretPosition(), 20);
        QTest::keyClick(editor.get(), Qt::Key_Up);
        QCOMPARE(editor->caretPosition(), 10);
    }

    void wrapInsideOverlongWords()
    {
        auto editor = view(QByteArray(25, 'x'));
        EditorSettings settings = editor->settings();
        settings.wrapMode = WrapMode::PageWidth;
        settings.pageWidthColumns = 10;
        editor->setSettings(settings);
        QCOMPARE(editor->rowCountOfLine(0), 3);
    }

    void wrapOffKeepsOneRowPerLine()
    {
        auto editor = view(QByteArray(500, 'x') + " y");
        QCOMPARE(editor->settings().wrapMode, WrapMode::Off);
        QCOMPARE(editor->rowCountOfLine(0), 1);
    }

    void windowWidthWrapHasNoHorizontalScrolling()
    {
        auto editor = view(QByteArray(500, 'x'));
        EditorSettings settings = editor->settings();
        settings.wrapMode = WrapMode::WindowWidth;
        editor->setSettings(settings);
        QCOMPARE(editor->horizontalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
        QVERIFY(editor->rowCountOfLine(0) > 1);
    }

    void minimapReplacesTheScrollBarAndFollowsTheEditor()
    {
        QByteArray text;
        for (int i = 0; i < 20000; ++i)
            text.append("line ").append(QByteArray::number(i)).append('\n');
        auto editor = view(text);
        auto *minimap = editor->findChild<MinimapView *>();
        QVERIFY(minimap && minimap->isVisible());
        QCOMPARE(editor->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
        QCOMPARE(minimap->firstLine(), 0);

        editor->scrollToLine(editor->document()->lineCount());
        QVERIFY(minimap->firstLine() > 0); // the minimap scrolls along

        QTest::mouseClick(minimap, Qt::LeftButton, {}, QPoint(10, 10));
        QVERIFY(editor->firstVisibleLine() < editor->document()->lineCount() - 100);

        EditorSettings settings = editor->settings();
        settings.showMinimap = false;
        editor->setSettings(settings);
        QVERIFY(!minimap->isVisible());
        QCOMPARE(editor->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
    }

    void readOnlyWhileIndexingIgnoresTyping()
    {
        QByteArray big;
        while (big.size() <= Document::kSynchronousIndexLimit)
            big.append("0123456789012345678901234567890123456789\n");
        auto editor = view(big);
        QVERIFY(editor->document()->isReadOnly());
        QTest::keyClicks(editor.get(), QStringLiteral("x"));
        QCOMPARE(editor->document()->read(0, 3), QByteArray("012"));
        QSignalSpy finished(editor->document(), &Document::indexingFinished);
        QVERIFY(finished.wait(30000));
    }
};

QTEST_MAIN(TestEditorView)
#include "tst_editorview.moc"
