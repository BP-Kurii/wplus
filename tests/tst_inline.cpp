// The grey inline preview: rules of the JSON format, Tab, typing
// along, Escape, and providers that answer later (e.g. an AI plugin).

#include "TestUtil.h"
#include "editor/CompletionPopup.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "editor/InlineSuggestionProviders.h"
#include "plugins/JsonPlugin.h"

#include <QTimer>
#include <QtTest>

using namespace wplus;

namespace {

const QByteArray kUsers = "[\n"
                          "  {\"id\": 1, \"name\": \"first\", \"login\": \"user-001\", \"active\": true},\n"
                          "  {\"id\": 2, \"name\": \"second\", \"login\": \"user-002\", \"active\": true},\n"
                          "  {\"id\": 3, \"name\": \"third\", \"login\": \"user-003\", \"active\": true}\n"
                          "]\n";

struct Editor
{
    Document document;
    JsonFormat json;
    InlineSuggestionProviders providers;
    std::unique_ptr<EditorView> view;

    explicit Editor(const QByteArray &text, qint64 caret)
    {
        document.insert(0, text);
        document.setLineEnding(Document::LineEnding::LF);
        view = std::make_unique<EditorView>(&document);
        EditorSettings settings;
        settings.autoFormat = false;
        view->setSettings(settings);
        view->setFormat(&json);
        view->setInlineSuggestionProviders(&providers);
        view->resize(700, 300);
        view->show();
        QTRY_VERIFY(view->structure()->tree() && !view->structure()->isPending());
        view->setFocus();
        view->setSelection(caret, caret);
    }
    QByteArray text() const { return document.read(0, document.size()); }
    void type(const QString &keys) { QTest::keyClicks(view.get(), keys); }
    void press(Qt::Key key) { QTest::keyClick(view.get(), key); }
};

// Answers every request after a while, like a model that takes time.
class SlowProvider : public InlineSuggestionProvider
{
public:
    QString answer = QStringLiteral("from the plugin");
    int requests = 0;
    void suggest(const InlineRequest &request, std::function<void(const QString &)> respond) override
    {
        ++requests;
        last = request;
        // Answered when the test says so (a timer raced with the test's checks under load).
        pending.push_back([respond, answer = answer] { respond(answer); });
    }
    // Delivers the answers, oldest first.
    void answerAll()
    {
        const auto answers = std::move(pending);
        pending.clear();
        for (const auto &answer : answers)
            answer();
    }
    InlineRequest last;
    std::vector<std::function<void()>> pending;
};

} // namespace

class TestInline : public QObject
{
    Q_OBJECT

private slots:
    void predictions_data()
    {
        QTest::addColumn<QList<QByteArray>>("values");
        QTest::addColumn<QByteArray>("next");
        QTest::newRow("counting") << QList<QByteArray>{"1", "2", "3"} << QByteArray("4");
        QTest::newRow("steps") << QList<QByteArray>{"10", "20", "30"} << QByteArray("40");
        QTest::newRow("down") << QList<QByteArray>{"5", "3"} << QByteArray("1");
        QTest::newRow("uneven") << QList<QByteArray>{"1", "2", "4"} << QByteArray();
        QTest::newRow("numbered") << QList<QByteArray>{"\"user 1\"", "\"user 2\""} << QByteArray("\"user 3\"");
        QTest::newRow("padded") << QList<QByteArray>{"\"item-007\"", "\"item-008\""} << QByteArray("\"item-009\"");
        QTest::newRow("suffix") << QList<QByteArray>{"\"a1.json\"", "\"a2.json\""} << QByteArray("\"a3.json\"");
        QTest::newRow("ordinal") << QList<QByteArray>{"\"first\"", "\"second\"", "\"third\""} << QByteArray("\"fourth\"");
        QTest::newRow("German") << QList<QByteArray>{"\"Erste\"", "\"Zweite\""} << QByteArray("\"Dritte\"");
        QTest::newRow("shared") << QList<QByteArray>{"false", "false", "true"} << QByteArray("false");
        QTest::newRow("all equal") << QList<QByteArray>{"\"de\"", "\"de\""} << QByteArray("\"de\"");
        QTest::newRow("names") << QList<QByteArray>{"\"Anna\"", "\"Bernd\""} << QByteArray();
        QTest::newRow("one value") << QList<QByteArray>{"1"} << QByteArray();
    }

    void predictions()
    {
        QFETCH(QList<QByteArray>, values);
        QFETCH(QByteArray, next);
        QCOMPARE(JsonFormat::predictNext(values), next);
    }

    // Settings: no grey suggestions when switched off (2026-11-14).
    void ghostTextCanBeSwitchedOff()
    {
        Editor editor(kUsers, kUsers.indexOf("true}\n]") + 5);
        EditorSettings settings = editor.view->settings();
        settings.ghostText = false;
        editor.view->setSettings(settings);
        editor.type(",");
        QTest::qWait(DocumentStructure::kDelayMs + 200);
        QVERIFY(editor.view->inlineSuggestion().isEmpty());
    }

    void newEntryAfterAComma()
    {
        Editor editor(kUsers, kUsers.indexOf("true}\n]") + 5);
        editor.type(",");
        QTRY_COMPARE(editor.view->inlineSuggestion(),
                     QStringLiteral(" {\"id\": 4, \"name\": \"fourth\", \"login\": \"user-004\", \"active\": true}"));
        QVERIFY(!editor.view->isCompletionVisible());
        QVERIFY(!editor.view->grab().isNull()); // drawn grey at the caret
        editor.press(Qt::Key_Tab);
        QVERIFY(editor.text().contains(
            "true}, {\"id\": 4, \"name\": \"fourth\", \"login\": \"user-004\", \"active\": true}\n]"));
        QVERIFY(editor.view->inlineSuggestion().isEmpty());
        editor.document.undo(); // one step
        QVERIFY(editor.text().contains("true},\n]"));
    }

    void newEntryOnTheNextLine()
    {
        Editor editor(kUsers, kUsers.indexOf("true}\n]") + 5);
        editor.press(Qt::Key_Return); // Auto-Sign adds the comma
        QTRY_VERIFY(editor.view->inlineSuggestion().startsWith("{\"id\": 4"));
    }

    void valueOfAKey()
    {
        const QByteArray text = "[{\"id\": 1}, {\"id\": 2}, {}]";
        Editor editor(text, text.indexOf("{}") + 1);
        editor.type("\"id\":");
        QTRY_COMPARE(editor.view->inlineSuggestion(), QStringLiteral("3"));
        editor.press(Qt::Key_Tab);
        QVERIFY(editor.text().contains("{\"id\": 3}"));
    }

    void typingAlongKeepsThePreview()
    {
        const QByteArray text = "[{\"n\": \"user 9\"}, {\"n\": \"user 10\"}, {\"n\": }]";
        Editor editor(text, text.lastIndexOf(": }") + 2);
        editor.type("\""); // Auto-Sign: "|" - the inside of the value is suggested
        QTRY_COMPARE(editor.view->inlineSuggestion(), QStringLiteral("user 11"));
        editor.type("us");
        QTRY_COMPARE(editor.view->inlineSuggestion(), QStringLiteral("er 11"));
        editor.type("x"); // something else: gone
        QTRY_VERIFY(editor.view->inlineSuggestion().isEmpty());
    }

    void escapeAndMovingDropIt()
    {
        Editor editor(kUsers, kUsers.indexOf("true}\n]") + 5);
        editor.type(",");
        QTRY_VERIFY(!editor.view->inlineSuggestion().isEmpty());
        editor.press(Qt::Key_Escape);
        QVERIFY(editor.view->inlineSuggestion().isEmpty());
        editor.press(Qt::Key_Tab); // a normal tab now
        QVERIFY(editor.text().contains("true},\t\n]"));

        Editor moved(kUsers, kUsers.indexOf("true}\n]") + 5);
        moved.type(",");
        QTRY_VERIFY(!moved.view->inlineSuggestion().isEmpty());
        moved.press(Qt::Key_Left);
        QVERIFY(moved.view->inlineSuggestion().isEmpty());
    }

    void autoSignOffShowsNothing()
    {
        Editor editor(kUsers, kUsers.indexOf("true}\n]") + 5);
        EditorSettings settings = editor.view->settings();
        settings.autoSign = false;
        editor.view->setSettings(settings);
        editor.type(",");
        QTest::qWait(DocumentStructure::kDelayMs + 100);
        QVERIFY(editor.view->inlineSuggestion().isEmpty());
    }

    void pluginsAnswerLater()
    {
        // Plain text inside a JSON string has no rule: the plugin is asked.
        const QByteArray text = "{\"note\": \"\"}";
        Editor editor(text, text.indexOf("\"\"") + 1);
        SlowProvider provider;
        editor.providers.add(&provider);
        editor.type("h");
        QTRY_COMPARE(provider.requests, 1); // once the structure matches the text
        QCOMPARE(provider.last.formatId, QStringLiteral("json"));
        QVERIFY(provider.last.before.endsWith(QStringLiteral("\"h")));
        QVERIFY(editor.view->inlineSuggestion().isEmpty()); // the answer takes a while
        provider.answerAll();
        QTRY_COMPARE(editor.view->inlineSuggestion(), QStringLiteral("from the plugin"));
        editor.press(Qt::Key_Tab);
        QVERIFY(editor.text().contains("\"hfrom the plugin\""));

        // An answer to an older request is ignored.
        provider.answer = QStringLiteral("for a");
        editor.type("a");
        QTRY_COMPARE(provider.requests, 2);
        provider.answer = QStringLiteral("for b");
        editor.type("b"); // before the answer to "a" arrives
        QTRY_COMPARE(provider.requests, 3);
        provider.answerAll(); // the answer to "a" first, then the one to "b"
        QTest::qWait(50);
        QCOMPARE(editor.view->inlineSuggestion(), QStringLiteral("for b"));
        editor.providers.remove(&provider);
    }
};

QTEST_MAIN(TestInline)
#include "tst_inline.moc"
