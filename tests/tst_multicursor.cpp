// Multiple cursors and column selection: typing, deleting, moving, copying and
// pasting at every cursor, Alt+drag, Ctrl+D, Ctrl+Alt+Up/Down, Alt+Shift+arrows, undo.

#include "TestUtil.h"
#include "core/Document.h"
#include "editor/EditorView.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QtTest>

using namespace wplus;

namespace {

struct Editor
{
    Document document;
    std::unique_ptr<EditorView> view;

    explicit Editor(const QByteArray &text)
    {
        document.insert(0, text);
        document.breakUndoGroup();
        document.setLineEnding(Document::LineEnding::LF);
        view = std::make_unique<EditorView>(&document);
        EditorSettings settings;
        settings.showMinimap = false;
        settings.autoSign = false;
        view->setSettings(settings);
        view->resize(600, 300);
    }
    QByteArray text() const { return document.read(0, document.size()); }
    void key(int key, Qt::KeyboardModifiers modifiers = {}, const QString &text = {})
    {
        QKeyEvent event(QEvent::KeyPress, key, modifiers, text);
        QCoreApplication::sendEvent(view.get(), &event);
    }
    void type(const QString &text)
    {
        for (const QChar c : text)
            key(0, {}, QString(c));
    }
    // "anchor-caret" of every cursor, by position.
    QString cursors() const
    {
        QStringList list;
        for (const EditorView::Cursor &c : view->cursors())
            list << QStringLiteral("%1-%2").arg(c.anchor).arg(c.caret);
        return list.join(QLatin1Char(' '));
    }
};

} // namespace

class TestMultiCursor : public QObject
{
    Q_OBJECT

private slots:
    void columnSelectionAndTyping()
    {
        Editor e("abc\ndef\nghi\n");
        e.view->selectColumn(1, 10); // from "a|bc" to "gh|i": the column of b, e, h
        QCOMPARE(e.view->cursorCount(), 3);
        QCOMPARE(e.cursors(), QStringLiteral("1-2 5-6 9-10"));
        e.type(QStringLiteral("X"));
        QCOMPARE(e.text(), QByteArray("aXc\ndXf\ngXi\n"));
        QCOMPARE(e.cursors(), QStringLiteral("2-2 6-6 10-10"));
        e.key(Qt::Key_Backspace);
        QCOMPARE(e.text(), QByteArray("ac\ndf\ngi\n"));
        e.view->undo(); // one step per key
        QCOMPARE(e.text(), QByteArray("aXc\ndXf\ngXi\n"));
        QCOMPARE(e.view->cursorCount(), 1); // undo goes back to one cursor
    }

    void shortLinesAndZeroWidthColumns()
    {
        Editor e("long line\nab\nanother one\n");
        e.view->selectColumn(5, 20); // x of "long |line" down to "another|"
        QCOMPARE(e.view->cursorCount(), 3);
        e.key(Qt::Key_Escape);
        QCOMPARE(e.view->cursorCount(), 1);
        // A column without width: a cursor per line; the short line gets one at its end.
        e.view->selectColumn(5, 18);
        QCOMPARE(e.cursors(), QStringLiteral("5-5 12-12 18-18"));
        e.type(QStringLiteral("|"));
        QCOMPARE(e.text(), QByteArray("long |line\nab|\nanoth|er one\n"));
    }

    void movingAndDeleting()
    {
        Editor e("one\ntwo\nsix\n");
        e.view->setSelection(0, 0);
        e.key(Qt::Key_Down, Qt::ControlModifier | Qt::AltModifier);
        e.key(Qt::Key_Down, Qt::ControlModifier | Qt::AltModifier);
        QCOMPARE(e.cursors(), QStringLiteral("0-0 4-4 8-8"));
        e.key(Qt::Key_End);
        QCOMPARE(e.cursors(), QStringLiteral("3-3 7-7 11-11"));
        e.type(QStringLiteral("!"));
        QCOMPARE(e.text(), QByteArray("one!\ntwo!\nsix!\n"));
        e.key(Qt::Key_Home);
        e.key(Qt::Key_Delete);
        QCOMPARE(e.text(), QByteArray("ne!\nwo!\nix!\n"));
        e.key(Qt::Key_Right, Qt::ShiftModifier);
        QCOMPARE(e.cursors(), QStringLiteral("0-1 4-5 8-9"));
        e.key(Qt::Key_Return);
        QCOMPARE(e.text(), QByteArray("\ne!\n\no!\n\nx!\n"));
    }

    void copyAndPasteOneLineEach()
    {
        Editor e("a=1\nb=2\nc=3\n");
        e.view->selectColumn(0, 9); // a, b, c
        e.view->copy();
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("a\nb\nc"));
        e.key(Qt::Key_End);
        e.view->pasteText(QStringLiteral("x\ny\nz\n")); // as many lines as cursors: one each
        QCOMPARE(e.text(), QByteArray("a=1x\nb=2y\nc=3z\n"));
        e.view->pasteText(QStringLiteral("!")); // otherwise all of it at every cursor
        QCOMPARE(e.text(), QByteArray("a=1x!\nb=2y!\nc=3z!\n"));
        e.view->selectColumn(2, 15);
        e.view->cut();
        QCOMPARE(e.text(), QByteArray("a=x!\nb=y!\nc=z!\n"));
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("1\n2\n3"));
    }

    void nextOccurrence()
    {
        Editor e("foo bar foo baz foo\n");
        e.view->setSelection(1, 1);
        e.key(Qt::Key_D, Qt::ControlModifier); // the word at the caret
        QCOMPARE(e.cursors(), QStringLiteral("0-3"));
        e.key(Qt::Key_D, Qt::ControlModifier);
        e.key(Qt::Key_D, Qt::ControlModifier);
        QCOMPARE(e.view->cursorCount(), 3);
        e.type(QStringLiteral("x"));
        QCOMPARE(e.text(), QByteArray("x bar x baz x\n"));
        e.view->undo(); // all three at once
        QCOMPARE(e.text(), QByteArray("foo bar foo baz foo\n"));
    }

    void keyboardColumnSelection()
    {
        Editor e("abcd\nefgh\nijkl\n");
        e.view->setSelection(1, 1);
        e.key(Qt::Key_Down, Qt::AltModifier | Qt::ShiftModifier);
        e.key(Qt::Key_Down, Qt::AltModifier | Qt::ShiftModifier);
        e.key(Qt::Key_Right, Qt::AltModifier | Qt::ShiftModifier);
        e.key(Qt::Key_Right, Qt::AltModifier | Qt::ShiftModifier);
        QCOMPARE(e.cursors(), QStringLiteral("1-3 6-8 11-13"));
        e.view->copy();
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("bc\nfg\njk"));
    }

    // on the view: whole document without a selection, one undo step each.
    void lineOperationsOnTheView()
    {
        Editor e("b\nc\na\nc\n");
        e.view->setSelection(0, 0);
        QVERIFY(e.view->sortSelectedLines(false));
        QCOMPARE(e.text(), QByteArray("a\nb\nc\nc\n"));
        QVERIFY(e.view->lineOperation(LineAction::RemoveDuplicates));
        QCOMPARE(e.text(), QByteArray("a\nb\nc\n"));
        e.view->setSelection(2, 2);
        QVERIFY(e.view->lineOperation(LineAction::MoveUp));
        QCOMPARE(e.text(), QByteArray("b\na\nc\n"));
        QCOMPARE(e.view->caretPosition(), qint64(0));
        QVERIFY(!e.view->lineOperation(LineAction::MoveUp)); // already at the top
        e.view->undo();
        QCOMPARE(e.text(), QByteArray("a\nb\nc\n"));
    }

    void mouse()
    {
        Editor e("abc\ndef\nghi\n");
        e.view->show();
        QVERIFY(QTest::qWaitForWindowExposed(e.view.get()));
        // Alt+click: one more cursor.
        e.view->setSelection(0, 0);
        const QRect line1 = static_cast<QWidget *>(e.view.get())->inputMethodQuery(Qt::ImCursorRectangle).toRect();
        e.view->setSelection(5, 5);
        const QRect line2 = static_cast<QWidget *>(e.view.get())->inputMethodQuery(Qt::ImCursorRectangle).toRect();
        e.view->setSelection(0, 0);
        QTest::mouseClick(e.view->viewport(), Qt::LeftButton, Qt::AltModifier, line2.center());
        QCOMPARE(e.view->cursorCount(), 2);
        // A plain click: one cursor again.
        QTest::mouseClick(e.view->viewport(), Qt::LeftButton, {}, line1.center());
        QCOMPARE(e.view->cursorCount(), 1);
        // Alt+drag over two lines.
        QTest::mousePress(e.view->viewport(), Qt::LeftButton, Qt::AltModifier, line1.center());
        QTest::mouseMove(e.view->viewport(), line2.center() + QPoint(0, 1));
        QTest::mouseRelease(e.view->viewport(), Qt::LeftButton, Qt::AltModifier, line2.center() + QPoint(0, 1));
        QCOMPARE(e.view->cursorCount(), 2);
    }
};

QTEST_MAIN(TestMultiCursor)
#include "tst_multicursor.moc"
