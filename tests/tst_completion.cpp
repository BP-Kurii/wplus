// Key autocompletion, with the example of the spec: in an array of
// objects the keys of the siblings come first, and after a comma a new entry
// with their structure is offered.

#include "TestUtil.h"
#include "editor/CompletionPopup.h"

#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "plugins/JsonPlugin.h"

#include <QtTest>

using namespace wplus;

namespace {

// The example of the spec: not every object has every key.
const QByteArray kUsers = "[\n"
                          "  {\"id\": 1, \"name\": \"first\"},\n"
                          "  {\"id\": 2, \"name\": \"second\"},\n"
                          "  {\"id\": 3, \"name\": \"third\", \"enabled\": false},\n"
                          "  {}\n"
                          "]\n";

struct Editor
{
    Document document;
    JsonFormat json;
    std::unique_ptr<EditorView> view;

    explicit Editor(const QByteArray &text, qint64 caret, bool autoSign = true)
    {
        document.insert(0, text);
        document.setLineEnding(Document::LineEnding::LF);
        view = std::make_unique<EditorView>(&document);
        EditorSettings settings;
        settings.autoSign = autoSign;
        settings.autoFormat = false;
        view->setSettings(settings);
        view->setFormat(&json);
        view->resize(600, 300);
        view->show();
        QTRY_VERIFY(view->structure()->tree() && !view->structure()->isPending());
        view->setFocus();
        view->setSelection(caret, caret);
    }
    QByteArray withCaret() const
    {
        QByteArray result = document.read(0, document.size());
        result.insert(view->caretPosition(), '|');
        return result;
    }
    QStringList labels() const
    {
        QStringList list;
        if (!view->isCompletionVisible())
            return list;
        for (int i = 0; i < view->completionPopup()->count(); ++i)
            list << view->completionPopup()->label(i);
        return list;
    }
    void type(const QString &keys) { QTest::keyClicks(view.get(), keys); }
    void press(Qt::Key key, Qt::KeyboardModifiers modifiers = {}) { QTest::keyClick(view.get(), key, modifiers); }
};

} // namespace

class TestCompletion : public QObject
{
    Q_OBJECT

private slots:
    // A long description never covers the value: the row keeps the label whole and shortens the
    // description; in the current row it runs from right to left (FHIR "gender").
    void longDetailsDoNotCoverTheLabel()
    {
        QWidget editor;
        CompletionPopup popup(&editor);
        // Three times the FHIR text: far longer than the row with any font, so the run takes many
        // seconds and the times below are inside it (with Windows' font one text was only 11 px
        // too long and its run was over after 250 ms, 2026-11-19).
        const QString longText = QStringLiteral("Administrative Gender - the gender that the patient is considered to have for administration and record keeping purposes. ")
                                     .repeated(3);
        std::vector<CompletionItem> items;
        for (const char *value : {"\"male\"", "\"female\"", "\"other\"", "\"unknown\""})
            items.push_back({QString::fromLatin1(value), longText, QByteArray(value)});
        popup.setItems(items);
        QVERIFY(popup.width() <= 520);
        QVERIFY(popup.currentDetailScrolls());
        QCOMPARE(popup.detailScroll(), 0);
        popup.advanceScrolling(500); // the pause at the start
        QCOMPARE(popup.detailScroll(), 0);
        popup.advanceScrolling(3000); // running
        QVERIFY(popup.detailScroll() > 0);
        const int running = popup.detailScroll();
        popup.advanceScrolling(60000 * 1000LL + 1); // somewhere in a later cycle: never beyond the end
        QVERIFY(popup.detailScroll() >= 0);
        popup.advanceScrolling(3500);
        QVERIFY(popup.detailScroll() >= running);
        // The row: the room for the detail never reaches into the label.
        const QFontMetrics metrics = popup.fontMetrics();
        const int room = CompletionPopup::detailRoom(metrics, popup.width() - 2, items.front().label);
        QVERIFY(room > 0);
        QVERIFY(metrics.horizontalAdvance(items.front().label) + room < popup.width() - 2);
        QCOMPARE(CompletionPopup::detailRoom(metrics, 100, QString(40, QLatin1Char('x'))), 0); // no room: no detail
        // Short details fit in the row: nothing runs.
        popup.setItems({{"name", "string", "\"name\": "}, {"age", "integer", "\"age\": "}});
        QVERIFY(!popup.currentDetailScrolls());
    }

    void siblingKeysComeFirst()
    {
        Editor editor(kUsers, kUsers.indexOf("{}") + 1); // in the empty fourth object
        editor.type("\"");                               // Auto-Sign: "|"
        QTRY_VERIFY(editor.view->isCompletionVisible());
        QCOMPARE(editor.labels(), (QStringList{"id", "name", "enabled"}));
        QCOMPARE(editor.view->completionPopup()->detail(0), QStringLiteral("in 3 of 3 entries"));
        QCOMPARE(editor.view->completionPopup()->detail(2), QStringLiteral("in 1 of 3 entries"));
    }

    void typingFiltersAndEnterInserts()
    {
        Editor editor(kUsers, kUsers.indexOf("{}") + 1);
        editor.type("\"na");
        QTRY_COMPARE(editor.labels(), (QStringList{"name", "enabled"})); // starting with it first, then containing it
        editor.press(Qt::Key_Return);
        QVERIFY(!editor.view->isCompletionVisible());
        // "name" is a string in its siblings: the caret goes between the quotes of its value.
        QVERIFY(editor.withCaret().contains("  {\"name\": \"|\"}\n"));
        editor.document.undo(); // one step
        QVERIFY(editor.document.read(0, editor.document.size()).contains("  {\"na\"}\n"));
    }

    void numbersGetNoQuotes()
    {
        Editor editor(kUsers, kUsers.indexOf("{}") + 1);
        editor.type("\"i");
        QTRY_COMPARE(editor.labels(), QStringList{"id"});
        editor.press(Qt::Key_Tab);
        QVERIFY(editor.withCaret().contains("  {\"id\": |}\n"));
    }

    void keysInTheObjectAreNotOfferedAgain()
    {
        const QByteArray text = "[{\"id\": 1, \"name\": \"a\"}, {\"id\": 2, }]";
        Editor editor(text, text.lastIndexOf(", }") + 2);
        editor.type("\"");
        QTRY_VERIFY(editor.view->isCompletionVisible());
        QCOMPARE(editor.labels(), QStringList{"name"});
    }

    void newEntryWithTheKnownStructure()
    {
        const qint64 afterThird = kUsers.indexOf("false}") + 6;
        Editor editor(kUsers, afterThird);
        editor.document.remove(kUsers.indexOf(",\n  {}"), 6); // without the empty fourth object
        editor.view->setSelection(afterThird, afterThird);
        editor.type(",");                         // shows the grey preview (tst_inline) ...
        editor.press(Qt::Key_Space, Qt::ControlModifier); // ... and Ctrl+Space the list with the entry
        QTRY_VERIFY(editor.view->isCompletionVisible());
        QCOMPARE(editor.labels(), QStringList{"New entry: id, name, enabled"});
        editor.press(Qt::Key_Return);
        QVERIFY(editor.withCaret().contains("\"enabled\": false}, {\"id\": 0|, \"name\": \"\", \"enabled\": false}\n]"));
        QCOMPARE(editor.view->selectedBytes(), QByteArray("0")); // typing replaces the placeholder
        editor.type("4");
        QVERIFY(editor.withCaret().contains("{\"id\": 4|, \"name\""));
    }

    void noKeysAtValuePositions()
    {
        const QByteArray text = "[{\"id\": 1}, {\"id\": }]";
        Editor editor(text, text.lastIndexOf(": }") + 2);
        editor.type("t");
        QTest::qWait(DocumentStructure::kDelayMs + 100);
        QVERIFY(!editor.view->isCompletionVisible());
    }

    // Settings: no list while typing, but Ctrl+Space still opens it (2026-11-14).
    void noListWhileTypingWhenSwitchedOff()
    {
        Editor editor(kUsers, kUsers.indexOf("{}") + 1);
        EditorSettings settings = editor.view->settings();
        settings.autoCompletion = false;
        editor.view->setSettings(settings);
        editor.type("\"");
        QTest::qWait(DocumentStructure::kDelayMs + 100);
        QVERIFY(!editor.view->isCompletionVisible());
        editor.press(Qt::Key_Space, Qt::ControlModifier);
        QTRY_VERIFY(editor.view->isCompletionVisible());
    }

    void controlSpaceAndEscape()
    {
        Editor editor(kUsers, kUsers.indexOf("{}") + 1, false); // Auto-Sign off: no list by itself
        editor.type("\"");
        QTest::qWait(DocumentStructure::kDelayMs + 100);
        QVERIFY(!editor.view->isCompletionVisible());
        editor.press(Qt::Key_Space, Qt::ControlModifier);
        QTRY_VERIFY(editor.view->isCompletionVisible());
        editor.press(Qt::Key_Down);
        QCOMPARE(editor.view->completionPopup()->currentIndex(), 1);
        editor.press(Qt::Key_Escape);
        QVERIFY(!editor.view->isCompletionVisible());
        QVERIFY(editor.withCaret().contains("  {\"|}\n"));
    }

    // Writes a picture of the list to $WPLUS_SCREENSHOT (for looking at it by hand).
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("WPLUS_SCREENSHOT is not set");
        Editor editor(kUsers, kUsers.indexOf("{}") + 1);
        editor.type("\"");
        QTRY_VERIFY(editor.view->isCompletionVisible());
        QVERIFY(editor.view->completionPopup()->grab().save(target));
    }

    // Writes a picture of the grey preview to $WPLUS_SCREENSHOT (for looking at it by hand).
    void screenshotInline()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("WPLUS_SCREENSHOT is not set");
        const qint64 afterThird = kUsers.indexOf("false}") + 6;
        Editor editor(kUsers, afterThird);
        editor.document.remove(kUsers.indexOf(",\n  {}"), 6);
        editor.view->setSelection(afterThird, afterThird);
        editor.type(",");
        QTRY_VERIFY(!editor.view->inlineSuggestion().isEmpty());
        QVERIFY(editor.view->grab().save(QString(target).replace(".png", "-inline.png")));
    }

    void keysElsewhereInTheFile()
    {
        const QByteArray text = "{\"server\": {\"host\": \"a\", \"port\": 80}, \"client\": {}}";
        Editor editor(text, text.lastIndexOf("{}") + 1);
        editor.type("\"");
        QTRY_VERIFY(editor.view->isCompletionVisible());
        const QStringList labels = editor.labels();
        QVERIFY(labels.contains("host"));
        QVERIFY(labels.contains("port"));
        QCOMPARE(editor.view->completionPopup()->detail(int(labels.indexOf("host"))), QStringLiteral("in this file"));
    }
};

QTEST_MAIN(TestCompletion)
#include "tst_completion.moc"
