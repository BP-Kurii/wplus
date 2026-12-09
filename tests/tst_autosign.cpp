// Auto-Sign: brackets and quotes are closed, Enter indents and adds
// missing commas, Backspace removes empty pairs - all switchable.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "editor/EditorView.h"
#include "editor/TypingBehavior.h"
#include "plugins/JsonPlugin.h"

#include <QAction>
#include <QSettings>
#include <QTabWidget>
#include <QToolBar>
#include <QtTest>

using namespace wplus;

namespace {

struct Editor
{
    Document document;
    JsonFormat json;
    std::unique_ptr<EditorView> view;

    explicit Editor(const QByteArray &text, qint64 caret, bool autoSign = true,
                    const std::function<void(EditorSettings &)> &change = {})
    {
        document.insert(0, text);
        document.setLineEnding(Document::LineEnding::LF); // as a loaded file with LF would have
        view = std::make_unique<EditorView>(&document);
        EditorSettings settings;
        settings.autoSign = autoSign;
        settings.autoFormat = false;
        if (change)
            change(settings);
        view->setSettings(settings);
        view->setFormat(&json);
        view->setSelection(caret, caret);
    }
    QByteArray text() const { return document.read(0, document.size()); }
    // The text with "|" at the caret.
    QByteArray withCaret() const
    {
        QByteArray result = text();
        result.insert(view->caretPosition(), '|');
        return result;
    }
    void type(const QString &keys) { QTest::keyClicks(view.get(), keys); }
    void press(Qt::Key key) { QTest::keyClick(view.get(), key); }
};

} // namespace

class TestAutoSign : public QObject
{
    Q_OBJECT

private slots:
    void bracketsAndQuotesAreClosed()
    {
        Editor editor("", 0);
        editor.type("{");
        QCOMPARE(editor.withCaret(), QByteArray("{|}"));
        editor.type("\"");
        QCOMPARE(editor.withCaret(), QByteArray("{\"|\"}"));
        editor.type("name\"");
        QCOMPARE(editor.withCaret(), QByteArray("{\"name\"|}")); // stepped over the closing quote
        editor.type(":");
        QCOMPARE(editor.withCaret(), QByteArray("{\"name\": |}"));
        editor.type("[1,2]");
        QCOMPARE(editor.withCaret(), QByteArray("{\"name\": [1,2]|}")); // "]" stepped over
        editor.type("}");
        QCOMPARE(editor.withCaret(), QByteArray("{\"name\": [1,2]}|"));
    }

    void noPairsWhereTheyDoNotFit()
    {
        Editor inString("\"text\"", 3); // inside a string: brackets are text
        inString.type("{[");
        QCOMPARE(inString.withCaret(), QByteArray("\"te{[|xt\""));
        Editor beforeWord("abc", 0); // something sticks to the right
        beforeWord.type("[\"");
        QCOMPARE(beforeWord.withCaret(), QByteArray("[\"|abc"));
    }

    void enterOpensABlockAndIndents()
    {
        Editor editor("{\n  \"a\": [|]\n}", 0);
        const qint64 caret = editor.text().indexOf('|');
        editor.document.remove(caret, 1);
        editor.view->setSelection(caret, caret);
        editor.press(Qt::Key_Return);
        // The document indents by two spaces: the new line gets one level more.
        QCOMPARE(editor.withCaret(), QByteArray("{\n  \"a\": [\n    |\n  ]\n}"));
        editor.type("1");
        editor.press(Qt::Key_Return); // after a value inside the array: a comma
        QCOMPARE(editor.withCaret(), QByteArray("{\n  \"a\": [\n    1,\n    |\n  ]\n}"));
    }

    void commasOnlyWhereNeeded()
    {
        Editor next("{\n  \"a\": 1,\n  \"b\": 2\n}", 0);
        next.view->setSelection(next.text().indexOf(','), next.text().indexOf(','));
        next.press(Qt::Key_Return); // a comma follows already
        QCOMPARE(next.withCaret(), QByteArray("{\n  \"a\": 1\n  |,\n  \"b\": 2\n}"));

        Editor root("{\"a\": 1}", 8); // the end of the root value: no comma
        root.press(Qt::Key_Return);
        QCOMPARE(root.withCaret(), QByteArray("{\"a\": 1}\n|"));

        Editor key("{\n  \"text\": \"a b\"\n}", 0);
        const qint64 inString = key.text().indexOf("a b") + 1;
        key.view->setSelection(inString, inString);
        key.press(Qt::Key_Return); // inside a string: just a line break
        QCOMPARE(key.withCaret(), QByteArray("{\n  \"text\": \"a\n  | b\"\n}"));
    }

    void backspaceRemovesEmptyPairs()
    {
        Editor editor("", 0);
        editor.type("[");
        editor.press(Qt::Key_Backspace);
        QCOMPARE(editor.withCaret(), QByteArray("|"));
        editor.type("\"");
        editor.press(Qt::Key_Backspace);
        QCOMPARE(editor.withCaret(), QByteArray("|"));
        editor.type("{x");
        editor.press(Qt::Key_Backspace);
        editor.press(Qt::Key_Backspace);
        QCOMPARE(editor.withCaret(), QByteArray("|"));
    }

    // Bug 2026-11-16 (the samples' manifest.json kept a ',' before ']'): what Enter after the
    // last value of an array does, and that undo and Backspace take it back completely.
    void enterAfterTheLastArrayValue()
    {
        const QByteArray line = "{\"e\": [\"a\", \"b\"], \"f\": 1}";
        const qint64 afterB = line.indexOf("\"b\"") + 3;
        Editor enter(line, afterB);
        enter.press(Qt::Key_Return);
        QVERIFY(enter.document.undo() >= 0);
        QCOMPARE(enter.text(), line);

        Editor back(line, afterB);
        back.press(Qt::Key_Return);
        back.press(Qt::Key_Backspace);
        QCOMPARE(back.text(), line); // no comma left behind
    }

    // Wish 2026-11-18: after typing a value the caret is in front of the closing quote that
    // Auto-Sign added; Enter there broke the string instead of starting the next entry.
    void enterInFrontOfTheClosingQuoteLeavesTheValue()
    {
        Editor editor("{\n  \n}", 4);
        editor.type("\"name\": \"Max"); // the space after ':' is typed by habit
        QCOMPARE(editor.withCaret(), QByteArray("{\n  \"name\": \"Max|\"\n}"));
        editor.press(Qt::Key_Return);
        QCOMPARE(editor.withCaret(), QByteArray("{\n  \"name\": \"Max\",\n  |\n}"));
        QVERIFY(editor.document.undo() >= 0); // one step
        QCOMPARE(editor.withCaret().replace("|", ""), QByteArray("{\n  \"name\": \"Max\"\n}"));

        Editor withComma("{\n  \"a\": \"x\",\n  \"b\": 1\n}", 11); // in front of "\","
        withComma.press(Qt::Key_Return);
        QCOMPARE(withComma.withCaret(), QByteArray("{\n  \"a\": \"x\",\n  |\n  \"b\": 1\n}"));

        Editor key("{\n  \"na\"\n}", 7); // a key: no comma
        key.press(Qt::Key_Return);
        QCOMPARE(key.withCaret(), QByteArray("{\n  \"na\"\n  |\n}"));

        Editor inArray("[\n  \"a\", \"b\"\n]", 11);
        inArray.press(Qt::Key_Return);
        QCOMPARE(inArray.withCaret(), QByteArray("[\n  \"a\", \"b\",\n  |\n]"));

        Editor off("{\n  \"a\": \"x\"\n}", 11, true, [](EditorSettings &s) { s.enterLeavesValue = false; });
        off.press(Qt::Key_Return);
        QCOMPARE(off.withCaret(), QByteArray("{\n  \"a\": \"x\n  |\"\n}"));
    }

    // Each part of Auto-Sign can be switched off (Preferences > Formatting > Editor Behavior).
    void behaviorSwitches()
    {
        Editor brackets("", 0, true, [](EditorSettings &s) { s.closeBrackets = false; });
        brackets.type("{\"");
        QCOMPARE(brackets.withCaret(), QByteArray("{\"|\""));

        Editor quotes("", 0, true, [](EditorSettings &s) { s.closeQuotes = false; });
        quotes.type("[\"");
        QCOMPARE(quotes.withCaret(), QByteArray("[\"|]"));

        Editor over("{\"a\"}", 3, true, [](EditorSettings &s) { s.typeOverClosing = false; });
        over.type("\"");
        QCOMPARE(over.withCaret(), QByteArray("{\"a\"|\"}"));

        Editor space("{\"a\"}", 4, true, [](EditorSettings &s) { s.spaceAfterSeparators = false; });
        space.type(":");
        QCOMPARE(space.withCaret(), QByteArray("{\"a\":|}"));

        Editor commas("{\n  \"a\": 1\n}", 10, true, [](EditorSettings &s) { s.addCommas = false; });
        commas.press(Qt::Key_Return);
        QCOMPARE(commas.withCaret(), QByteArray("{\n  \"a\": 1\n  |\n}"));

        Editor block("{}", 1, true, [](EditorSettings &s) { s.enterOpensBlock = false; });
        block.press(Qt::Key_Return);
        QCOMPARE(block.withCaret(), QByteArray("{\n|}"));

        Editor pairs("[]", 1, true, [](EditorSettings &s) { s.backspaceRemovesPairs = false; });
        pairs.press(Qt::Key_Backspace);
        QCOMPARE(pairs.withCaret(), QByteArray("|]"));

        Editor home("  abc", 5, true, [](EditorSettings &s) { s.smartHome = false; });
        home.press(Qt::Key_Home);
        QCOMPARE(home.withCaret(), QByteArray("|  abc"));
        Editor smart("  abc", 5);
        smart.press(Qt::Key_Home);
        QCOMPARE(smart.withCaret(), QByteArray("  |abc"));

        // Tags (XML): by the shape of the plugin's action.
        EditorSettings noTags;
        noTags.closeTags = false;
        QVERIFY(!adjustTyping(TypingAction{"></a>", 1, 0, 0}, TypingKey::Character, U'>', noTags));
        QVERIFY(adjustTyping(TypingAction{"></a>", 1, 0, 0}, TypingKey::Character, U'>', EditorSettings{}));
        EditorSettings noQuotes;
        noQuotes.closeQuotes = false;
        const auto attribute = adjustTyping(TypingAction{"=\"\"", 2, 0, 0}, TypingKey::Character, U'=', noQuotes);
        QVERIFY(attribute);
        QCOMPARE(attribute->text, QByteArray("=\""));
    }

    void oneUndoStepPerKey()
    {
        Editor editor("", 0);
        editor.type("{");
        editor.press(Qt::Key_Return);
        QVERIFY(editor.document.undo() >= 0);
        QCOMPARE(editor.text(), QByteArray("{}"));
    }

    void offTypesPlainCharacters()
    {
        Editor editor("", 0, false);
        editor.type("{\"");
        QCOMPARE(editor.withCaret(), QByteArray("{\"|"));
        editor.press(Qt::Key_Return);
        editor.press(Qt::Key_Backspace);
        QCOMPARE(editor.withCaret(), QByteArray("{\"|"));
    }

    void plainTextHasNoAutoSign()
    {
        Document document;
        EditorView view(&document); // no format
        QTest::keyClicks(&view, "{\"");
        QCOMPARE(document.read(0, document.size()), QByteArray("{\""));
    }

    void toolbarAndMenuToggle()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "a.json", "")});
        QAction *toggle = window.findChild<QAction *>("toggleAutoSign");
        QVERIFY(toggle);
        QVERIFY(toggle->isChecked());
        QVERIFY(window.findChild<QToolBar *>()->actions().contains(toggle));
        auto *view = window.currentEditor();
        QTest::keyClicks(view, "{");
        QCOMPARE(view->document()->read(0, 2), QByteArray("{}"));
        toggle->trigger();
        QVERIFY(!settings.values().editor.autoSign);
        QTest::keyClicks(view, "[");
        QCOMPARE(view->document()->read(0, 3), QByteArray("{[}"));
    }
};

QTEST_MAIN(TestAutoSign)
#include "tst_autosign.moc"
