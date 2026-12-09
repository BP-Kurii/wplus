// Folding: the model, the editor, JSON with and without whitespace,
// mouse clicks in the fold margin and the View menu.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "editor/FoldingModel.h"
#include "plugins/JsonPlugin.h"

#include <QAction>
#include <QSettings>
#include <QTabWidget>
#include <QtTest>

using namespace wplus;

namespace {

using Fold = FoldingModel::Fold;

// An editor with a JSON document whose structure tree is ready.
struct Editor
{
    Document document;
    JsonFormat json;
    std::unique_ptr<EditorView> view;

    explicit Editor(const QByteArray &text)
    {
        document.insert(0, text);
        view = std::make_unique<EditorView>(&document);
        view->resize(600, 400);
        view->setFormat(&json);
        waitForTree();
    }
    void waitForTree() const
    {
        QTRY_VERIFY(view->structure()->tree() && !view->structure()->isPending());
    }
    QStringList regions() const
    {
        QStringList list;
        for (const FoldRegion &region : view->structure()->foldRegions())
            list << QStringLiteral("%1-%2").arg(region.startLine + 1).arg(region.endLine + 1);
        return list;
    }
    qint64 lineStart(qint64 line) const { return document.lineStart(line); }
};

// The same data as pretty JSON, compact JSON and mixed.
const QByteArray kPretty = "{\n"
                           "  \"users\": [\n"
                           "    {\n"
                           "      \"id\": 1,\n"
                           "      \"tags\": [\"a\", \"b\"]\n"
                           "    },\n"
                           "    {\n"
                           "      \"id\": 2\n"
                           "    }\n"
                           "  ],\n"
                           "  \"count\": 2\n"
                           "}\n";
const QByteArray kCompact = "{\"users\":[{\"id\":1,\"tags\":[\"a\",\"b\"]},{\"id\":2}],\"count\":2}\n";
const QByteArray kMixed = "{\"users\":[{\"id\":1,\n"
                          "\"tags\":[\"a\",\"b\"]},\n"
                          "    {  \"id\" :  2  }\n"
                          "  ],\"count\":2}\n";

} // namespace

class TestFolding : public QObject
{
    Q_OBJECT

private slots:
    // ---------------------------------------------------------------- model

    void modelMapsVisibleLines()
    {
        FoldingModel model;
        QVERIFY(model.fold(2, 5)); // hides 3..5
        QVERIFY(model.fold(10, 12)); // hides 11..12
        QCOMPARE(model.hiddenCount(), 5);
        QVERIFY(!model.isHidden(2));
        QVERIFY(model.isHidden(3));
        QVERIFY(model.isHidden(5));
        QVERIFY(!model.isHidden(6));
        QCOMPARE(model.visibleIndex(2), 2);
        QCOMPARE(model.visibleIndex(4), 2); // hidden: its header
        QCOMPARE(model.visibleIndex(6), 3);
        QCOMPARE(model.visibleIndex(13), 8);
        for (qint64 v = 0; v < 10; ++v)
            QCOMPARE(model.visibleIndex(model.lineAtVisibleIndex(v)), v);
        QCOMPARE(model.lineAtVisibleIndex(3), 6);
        QCOMPARE(model.lineAtVisibleIndex(8), 13);
        QCOMPARE(model.nextVisible(2), 6);
        QCOMPARE(model.previousVisible(6), 2);
        QCOMPARE(model.previousVisible(0), -1);
    }

    void nestedFoldsStayFoldedInside()
    {
        FoldingModel model;
        model.fold(4, 6);
        model.fold(2, 8);
        QCOMPARE(model.hiddenCount(), 6); // 3..8
        QVERIFY(model.unfold(2));
        QCOMPARE(model.hiddenCount(), 2); // the inner fold is still there
        QVERIFY(model.isHidden(5));
        QVERIFY(model.unfoldContaining(5));
        QVERIFY(model.isEmpty());
    }

    void editsMoveOrOpenFolds()
    {
        FoldingModel model;
        model.fold(5, 8);
        model.onLinesEdited(1, 0, 2); // two lines inserted above
        QCOMPARE(model.folds(), (std::vector<Fold>{{7, 10}}));
        model.onLinesEdited(7, 0, 0); // typing in the header line
        QCOMPARE(model.folds(), (std::vector<Fold>{{7, 10}}));
        model.onLinesEdited(20, 3, 0); // below
        QCOMPARE(model.folds(), (std::vector<Fold>{{7, 10}}));
        model.onLinesEdited(7, 0, 1); // a line break in the header line opens it
        QVERIFY(model.isEmpty());
        model.fold(2, 4);
        model.onLinesEdited(0, 1, 0); // a line removed above
        QCOMPARE(model.folds(), (std::vector<Fold>{{1, 3}}));
    }

    // ---------------------------------------------------------------- whitespace variants

    void regionsDependOnLinesNotOnWhitespace()
    {
        QCOMPARE(Editor(kPretty).regions(), (QStringList{"1-12", "2-10", "3-6", "7-9"}));
        QCOMPARE(Editor(kCompact).regions(), QStringList{}); // one line: nothing to fold
        QCOMPARE(Editor(kMixed).regions(), (QStringList{"1-4"})); // users, first object start on line 1 too
        QCOMPARE(Editor("[\n\n\n   {  }  ,\n\t{\n\n}\n\n]").regions(), (QStringList{"1-9", "5-7"}));
        QCOMPARE(Editor("{\r\n  \"a\": [\r\n    1\r\n  ]\r\n}").regions(), (QStringList{"1-5", "2-4"}));
    }

    // ---------------------------------------------------------------- inside formatted lines

    void compactJsonFoldsInsideTheLine()
    {
        Editor editor(kCompact); // shown formatted: 15 rows of one line
        EditorView &view = *editor.view;
        QCOMPARE(view.rowCountOfLine(0), 15);
        const qint64 user = kCompact.indexOf("{\"id\":1"); // the first user object
        QVERIFY(view.toggleInlineFold(user));
        QVERIFY(view.isInlineFolded(user));
        // { ⋯ }, replaces "id":1, / "tags":[ / "a", / "b" / ] / },
        QCOMPARE(view.rowCountOfLine(0), 9);
        QVERIFY(view.folding().isEmpty()); // no line folds involved
        QVERIFY(!view.grab().isNull());
        QVERIFY(view.toggleInlineFold(user));
        QCOMPARE(view.rowCountOfLine(0), 15);
    }

    void caretSkipsAndOpensInlineFolds()
    {
        Editor editor(kCompact);
        EditorView &view = *editor.view;
        const qint64 user = kCompact.indexOf("{\"id\":1");
        const qint64 afterUser = kCompact.indexOf(",{\"id\":2"); // right after its closing bracket
        view.toggleInlineFold(user);
        view.setSelection(user + 1, user + 1); // right after "{", before the placeholder
        QVERIFY(view.isInlineFolded(user));
        QTest::keyClick(&view, Qt::Key_Right); // over the folded block
        QVERIFY(view.caretPosition() > afterUser);
        QVERIFY(view.isInlineFolded(user));
        QTest::keyClick(&view, Qt::Key_Left);
        QCOMPARE(view.caretPosition(), user + 1);
        view.setSelection(user + 5, user + 5); // inside, e.g. a search result
        QVERIFY(!view.isInlineFolded(user));
    }

    void foldAllAndCurrentLevelInsideTheLine()
    {
        Editor editor(kCompact);
        EditorView &view = *editor.view;
        view.setSelection(kCompact.indexOf("\"a\""), kCompact.indexOf("\"a\"")); // in the tags array
        QVERIFY(view.foldAt(0));
        QVERIFY(view.isInlineFolded(kCompact.indexOf("[\"a\"")));
        view.foldAll();
        QCOMPARE(view.rowCountOfLine(0), 1); // { ⋯ }
        QCOMPARE(view.caretPosition(), 1);   // before the placeholder
        view.unfoldAll();
        QVERIFY(view.inlineFolds().empty());
        QCOMPARE(view.rowCountOfLine(0), 15);
    }

    void inlineFoldsFollowEdits()
    {
        Editor editor(kCompact);
        EditorView &view = *editor.view;
        const qint64 user = kCompact.indexOf("{\"id\":2");
        view.toggleInlineFold(user);
        editor.document.insert(0, "  ");
        QVERIFY(view.isInlineFolded(user + 2));
        editor.waitForTree();
        QVERIFY(view.isInlineFolded(user + 2)); // still a block in the new tree
        editor.document.insert(user + 2 + 6, "0"); // inside the folded block: it opens
        QVERIFY(view.inlineFolds().empty());
    }

    void rawViewIgnoresInlineFolds()
    {
        Editor editor(kCompact);
        EditorView &view = *editor.view;
        view.toggleInlineFold(0);
        EditorSettings settings = view.settings();
        settings.autoFormat = false;
        view.setSettings(settings);
        QCOMPARE(view.rowCountOfLine(0), 1);
        QCOMPARE(view.displayedLineText(0), QString::fromUtf8(kCompact.trimmed())); // the whole raw line
    }

    void clickInTheFoldMarginOnARow()
    {
        Editor editor(kCompact);
        EditorView &view = *editor.view;
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        const int lineHeight = view.fontMetrics().height();
        // Row 2 is the first user "{" (rows: { / "users":[ / { / ...).
        const QPoint row2(view.foldMarginX() + 5, 2 * lineHeight + lineHeight / 2);
        QTest::mouseClick(view.viewport(), Qt::LeftButton, {}, row2);
        QVERIFY(view.isInlineFolded(kCompact.indexOf("{\"id\":1")));
        QTest::mouseClick(view.viewport(), Qt::LeftButton, {}, row2);
        QVERIFY(view.inlineFolds().empty());
        // Row 0, the root "{" of the single line, folds everything.
        QTest::mouseClick(view.viewport(), Qt::LeftButton, {}, QPoint(view.foldMarginX() + 5, lineHeight / 2));
        QVERIFY(view.isInlineFolded(0));
        QCOMPARE(view.rowCountOfLine(0), 1);
    }

    void mixedLinesUseBothKinds()
    {
        // Line 2 holds a compact object; the outer array spans lines.
        const QByteArray text = "[\n  {\"id\":1,\"tags\":[\"a\",\"b\"]},\n  {\"id\":2}\n]\n";
        Editor editor(text);
        EditorView &view = *editor.view;
        QVERIFY(view.toggleFold(0)); // the array: a line fold
        QVERIFY(view.isFolded(0));
        view.unfoldAll();
        const qint64 object = text.indexOf("{\"id\":1");
        QVERIFY(view.toggleInlineFold(object)); // the object inside line 2: an inline fold
        QCOMPARE(view.rowCountOfLine(1), 1);
    }

    // ---------------------------------------------------------------- editor

    void foldHidesLinesAndKeepsTheHeader()
    {
        Editor editor(kPretty);
        EditorView &view = *editor.view;
        QVERIFY(view.toggleFold(1)); // "users": [
        QVERIFY(view.isFolded(1));
        QCOMPARE(view.folding().hiddenCount(), 8); // lines 3..10 (1-based)
        QVERIFY(view.displayedLineText(1).contains("\"users\""));

        // Down from the header goes to the line after the folded block.
        view.setSelection(editor.lineStart(1), editor.lineStart(1));
        QTest::keyClick(&view, Qt::Key_Down);
        QCOMPARE(view.caretLine(), 10); // "count"
        QTest::keyClick(&view, Qt::Key_Up);
        QCOMPARE(view.caretLine(), 1);
        QVERIFY(view.isFolded(1));
        QVERIFY(!view.grab().isNull()); // draws the "⋯ ]," placeholder
    }

    void caretInsideAFoldOpensIt()
    {
        Editor editor(kPretty);
        EditorView &view = *editor.view;
        view.toggleFold(2);
        QVERIFY(view.isFolded(2));
        view.setSelection(editor.lineStart(3), editor.lineStart(3)); // e.g. a search result in it
        QVERIFY(!view.isFolded(2));
    }

    void foldingMovesTheCaretOutOfTheBlock()
    {
        Editor editor(kPretty);
        EditorView &view = *editor.view;
        view.setSelection(editor.lineStart(3), editor.lineStart(3)); // inside the first user
        QVERIFY(view.foldAt(view.caretLine()));
        QVERIFY(view.isFolded(2));
        QCOMPARE(view.caretLine(), 2);
        QVERIFY(view.foldAt(view.caretLine())); // again: the next level (the array)
        QVERIFY(view.isFolded(1));
        QCOMPARE(view.caretLine(), 1);
        QVERIFY(view.unfoldAt(1));
        QVERIFY(view.isFolded(2)); // the inner fold stays
    }

    void foldAllAndUnfoldAll()
    {
        Editor editor(kPretty);
        EditorView &view = *editor.view;
        view.setSelection(editor.lineStart(4), editor.lineStart(4));
        view.foldAll();
        QCOMPARE(view.folding().folds().size(), size_t(4));
        QCOMPARE(view.folding().hiddenCount(), 11); // only the first line stays
        QCOMPARE(view.caretLine(), 0);
        view.unfoldAll();
        QVERIFY(view.folding().isEmpty());
    }

    void editsAboveMoveTheFold()
    {
        Editor editor(kPretty);
        EditorView &view = *editor.view;
        view.toggleFold(6); // the second user
        editor.document.insert(editor.lineStart(1), "  \"new\": 0,\n");
        QVERIFY(view.isFolded(7));
        QVERIFY(!view.isFolded(6));
        editor.waitForTree();
        QVERIFY(view.isFolded(7)); // still a region in the new tree
        QCOMPARE(view.folding().folds(), (std::vector<Fold>{{7, 9}}));
    }

    void foldsThatAreNoLongerRegionsDisappear()
    {
        Editor editor(kPretty);
        EditorView &view = *editor.view;
        view.toggleFold(6);
        // Make the second user a one-line object by editing its header line (the fold survives that edit).
        const qint64 start = editor.lineStart(6);
        editor.document.replace(start, editor.lineStart(7) - start, "    {},\n");
        editor.waitForTree();
        QVERIFY(!view.isFolded(6));
    }

    void reloadingTheTextClearsFolds()
    {
        QTemporaryDir dir;
        Editor editor(kPretty);
        EditorView &view = *editor.view;
        view.toggleFold(1);
        QVERIFY(editor.document.load(test::writeFile(dir, "other.json", kPretty)));
        QVERIFY(view.folding().isEmpty());
    }

    void scrollingCountsVisibleLines()
    {
        QByteArray text = "[\n";
        for (int i = 0; i < 200; ++i)
            text += "  {\n    \"i\": " + QByteArray::number(i) + "\n  },\n";
        text += "  0\n]\n";
        Editor editor(text);
        EditorView &view = *editor.view;
        view.foldAll();
        view.unfoldAt(0); // all objects folded, the array open: 1 + 200 + 2 visible lines
        QCOMPARE(view.folding().hiddenCount(), 400);
        view.scrollToLine(3 * 150 + 1); // the header of object 150
        QCOMPARE(view.firstVisibleLine(), 3 * 150 + 1);
        view.scrollToLine(3 * 150 + 2); // hidden: shows its header
        QCOMPARE(view.firstVisibleLine(), 3 * 150 + 1);
        QVERIFY(!view.grab().isNull());
    }

    void clickInTheFoldMarginToggles()
    {
        Editor editor(kPretty);
        EditorView &view = *editor.view;
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QVERIFY(view.foldMarginX() >= 0);
        const int lineHeight = view.fontMetrics().height();
        const QPoint secondLine(view.foldMarginX() + 5, lineHeight + lineHeight / 2);
        QCOMPARE(view.lineAtPoint(secondLine), 1);
        QTest::mouseClick(view.viewport(), Qt::LeftButton, {}, secondLine);
        QVERIFY(view.isFolded(1));
        QTest::mouseClick(view.viewport(), Qt::LeftButton, {}, secondLine);
        QVERIFY(!view.isFolded(1));
    }

    // Writes a picture to $WPLUS_SCREENSHOT (for looking at it by hand).
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("WPLUS_SCREENSHOT is not set");
        Editor editor(kPretty);
        editor.view->resize(520, 230);
        editor.view->toggleFold(2);
        editor.view->setSelection(editor.lineStart(10) + 4, editor.lineStart(10) + 4);
        QVERIFY(editor.view->grab().save(target));
        Editor compact(kCompact); // folded inside a formatted line
        compact.view->resize(520, 300);
        compact.view->toggleInlineFold(kCompact.indexOf("{\"id\":1"));
        compact.view->setSelection(2, 2);
        QVERIFY(compact.view->grab().save(QString(target).replace(".png", "-inline.png")));
    }

    void plainTextHasNoFoldMargin()
    {
        Document document;
        document.insert(0, "a\nb\n");
        EditorView view(&document);
        QCOMPARE(view.foldMarginX(), -1);
        QVERIFY(!view.foldAt(0));
    }

    void viewMenuFoldsTheCurrentDocument()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "users.json", kPretty)});
        auto *view = window.currentEditor();
        QTRY_VERIFY(view->structure()->tree() && !view->structure()->isPending());

        window.findChild<QAction *>("foldAll")->trigger();
        QCOMPARE(view->folding().folds().size(), size_t(4));
        window.findChild<QAction *>("unfoldAll")->trigger();
        QVERIFY(view->folding().isEmpty());
        view->setSelection(view->document()->lineStart(4), view->document()->lineStart(4));
        window.findChild<QAction *>("foldCurrent")->trigger();
        QVERIFY(view->isFolded(2));
        window.findChild<QAction *>("unfoldCurrent")->trigger();
        QVERIFY(!view->isFolded(2));
    }
};

QTEST_MAIN(TestFolding)
#include "tst_folding.moc"
