// Display formatting: JSON is shown one value per row with
// indentation, as visual rows of the real lines (like word wrap). The file
// is never changed. With the setting off, the raw text is shown.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "plugins/JsonPlugin.h"

#include <QAction>
#include <QSettings>
#include <QTabWidget>
#include <QtTest>

using namespace wplus;

namespace {

// Rows of `line` as JSON would split them: "offset@depth" of every break.
QStringList breaks(const QByteArray &line)
{
    JsonFormat json;
    std::vector<Token> tokens;
    std::unique_ptr<SyntaxHighlighter>(json.createHighlighter())->highlightLine(line, tokens);
    std::vector<LineBreak> result;
    json.formatLine(line, tokens, result);
    QStringList list;
    for (const LineBreak &b : result)
        list << QStringLiteral("%1@%2").arg(QString::fromUtf8(line.mid(b.offset, 6))).arg(b.depth);
    return list;
}

struct Editor
{
    Document document;
    JsonFormat json;
    std::unique_ptr<EditorView> view;

    explicit Editor(const QByteArray &text, bool autoFormat = true)
    {
        document.insert(0, text);
        view = std::make_unique<EditorView>(&document);
        view->resize(500, 300);
        EditorSettings settings;
        settings.autoFormat = autoFormat;
        view->setSettings(settings);
        view->setFormat(&json);
        view->setSelection(0, 0);
    }
};

} // namespace

class TestAutoFormat : public QObject
{
    Q_OBJECT

private slots:
    void jsonBreaks()
    {
        QCOMPARE(breaks("{\"a\":1,\"b\":[1,2],\"c\":{}}"),
                 (QStringList{"\"a\":1,@1", "\"b\":[1@1", "1,2],\"@2", "2],\"c\"@2", "],\"c\":@1", "\"c\":{}@1", "}@0"}));
        QCOMPARE(breaks("[]"), QStringList{});
        QCOMPARE(breaks("[ ]"), QStringList{});
        QCOMPARE(breaks("{ }"), QStringList{});
        // Pretty-printed lines stay as they are.
        QCOMPARE(breaks("  \"users\": ["), QStringList{});
        QCOMPARE(breaks("    {\"id\": 1},"), (QStringList{"\"id\": @1", "},@0"}));
        QCOMPARE(breaks("  ],"), QStringList{});
        QCOMPARE(breaks("  }"), QStringList{});
        // Brackets and commas inside strings do not count.
        QCOMPARE(breaks("{\"a,{[\": \"x,]}\"}"), (QStringList{"\"a,{[\"@1", "}@0"}));
        // Closing first (the end of a block that started on an earlier line).
        QCOMPARE(breaks("]},\"next\":1}"), (QStringList{"},\"nex@-2", "\"next\"@-2", "}@-3"}));
    }

    void compactJsonIsShownFormatted()
    {
        Editor editor("{\"name\":\"w+\",\"tags\":[\"a\",\"b\"],\"empty\":{},\"nested\":{\"x\":1}}\n");
        EditorView &view = *editor.view;
        // { / "name" / "tags":[ / "a", / "b" / ], / "empty":{}, / "nested":{ / "x":1 / } / }
        QCOMPARE(view.rowCountOfLine(0), 11);
        QCOMPARE(editor.document.lineCount(), 2); // the text itself keeps its one line
        QVERIFY(!view.grab().isNull());
    }

    void rawViewWhenOff()
    {
        Editor editor("{\"name\":\"w+\",\"tags\":[\"a\",\"b\"]}\n", false);
        QCOMPARE(editor.view->rowCountOfLine(0), 1);
        EditorSettings settings = editor.view->settings();
        settings.autoFormat = true;
        editor.view->setSettings(settings);
        QVERIFY(editor.view->rowCountOfLine(0) > 1);
    }

    void plainTextIsNeverFormatted()
    {
        Document document;
        document.insert(0, "{\"a\":1,\"b\":2}");
        EditorView view(&document); // no format
        EditorSettings settings;
        settings.autoFormat = true;
        view.setSettings(settings);
        QCOMPARE(view.rowCountOfLine(0), 1);
    }

    void prettyJsonLooksTheSame()
    {
        Editor editor("{\n  \"users\": [\n    1,\n    2\n  ],\n  \"x\": {}\n}\n");
        for (qint64 line = 0; line < editor.document.lineCount(); ++line)
            QCOMPARE(editor.view->rowCountOfLine(line), 1);
    }

    void caretMovesThroughTheRows()
    {
        const QByteArray text = "{\"a\":1,\"b\":[true,false]}";
        Editor editor(text);
        EditorView &view = *editor.view;
        QCOMPARE(view.rowCountOfLine(0), 7); // { / "a":1, / "b":[ / true, / false / ] / }
        QTest::keyClick(&view, Qt::Key_Down);
        QCOMPARE(view.caretPosition(), 1); // start of "a":1,
        QTest::keyClick(&view, Qt::Key_Down);
        QCOMPARE(view.caretPosition(), text.indexOf("\"b\""));
        QTest::keyClick(&view, Qt::Key_Down);
        QCOMPARE(view.caretPosition(), text.indexOf("true"));
        QTest::keyClick(&view, Qt::Key_End); // End goes to the end of the real line
        QCOMPARE(view.caretPosition(), text.size());
    }

    void editingInAFormattedLineChangesOnlyWhatIsTyped()
    {
        QTemporaryDir dir;
        Document document;
        const QByteArray text = "{\"a\":1,\"b\":2}";
        QVERIFY(document.load(test::writeFile(dir, "x.json", text)));
        EditorView view(&document);
        JsonFormat json;
        view.setFormat(&json);
        view.setSelection(text.indexOf('2'), text.indexOf('2') + 1);
        QTest::keyClicks(&view, "3");
        QVERIFY(document.save());
        QCOMPARE(test::readFile(document.filePath()), QByteArray("{\"a\":1,\"b\":3}")); // no added line breaks
    }

    void blanksAfterABreakTakeNoSpace()
    {
        Editor spaced("{\"a\": 1,     \"b\": 2}");
        Editor tight("{\"a\": 1,\"b\": 2}");
        QCOMPARE(spaced.view->rowCountOfLine(0), tight.view->rowCountOfLine(0));
        // Clicking at the indentation of the "b" row puts the caret at "b", not in the blanks.
        QVERIFY(!spaced.view->grab().isNull());
    }

    void unicodeInFormattedJson()
    {
        Editor editor(QStringLiteral("{\"名前\":\"東京 🗼\",\"👨‍👩‍👧\":[\"🇩🇪\",\"é\"]}").toUtf8());
        QCOMPARE(editor.view->rowCountOfLine(0), 7);
        QVERIFY(!editor.view->grab().isNull());
    }

    void formattingWorksWithWordWrapAndFolding()
    {
        QByteArray text = "[\n";
        for (int i = 0; i < 5; ++i)
            text += "  {\"id\":" + QByteArray::number(i) + ",\"text\":\"" + QByteArray(120, 'x') + "\"},\n";
        text += "  {}\n]\n";
        Editor editor(text);
        EditorView &view = *editor.view;
        EditorSettings settings = view.settings();
        settings.wrapMode = WrapMode::WindowWidth;
        view.setSettings(settings);
        QVERIFY(view.rowCountOfLine(1) >= 4); // { / "id":0, / "text":... (wrapped) / },
        QTRY_VERIFY(view.structure()->tree() && !view.structure()->isPending());
        view.foldAll();
        QVERIFY(!view.folding().isEmpty());
        QVERIFY(!view.grab().isNull());
    }

    void wheelScrollsInsideOneLongLine()
    {
        QByteArray text = "[";
        for (int i = 0; i < 500; ++i)
            text += (i ? "," : "") + QByteArray::number(i);
        text += "]";
        Editor editor(text);
        EditorView &view = *editor.view;
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QCOMPARE(view.rowCountOfLine(0), 502);
        QWheelEvent wheel(QPointF(100, 100), view.mapToGlobal(QPointF(100, 100)), {}, QPoint(0, -120 * 10), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view.viewport(), &wheel);
        QCOMPARE(view.firstVisibleLine(), 0); // still the same line ...
        QTest::mouseClick(view.viewport(), Qt::LeftButton, {}, QPoint(view.gutterWidth() + 20, 3));
        QVERIFY(view.caretPosition() > 50); // ... but scrolled down inside it
    }

    void viewMenuToggle()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "min.json", "{\"a\":1,\"b\":2}")});
        auto *view = window.currentEditor();
        QAction *toggle = window.findChild<QAction *>("toggleAutoFormat");
        QVERIFY(toggle->isChecked()); // on by default
        QCOMPARE(view->rowCountOfLine(0), 4);
        toggle->trigger();
        QVERIFY(!settings.values().editor.autoFormat);
        QCOMPARE(view->rowCountOfLine(0), 1);
    }

    // A page on one line (minified, saved from the web) is shown like a pretty-printed one:
    // block elements on rows of their own, indented; scripts and styles by their language.
    void htmlPageOnOneLine()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "page.html",
                                          "<!DOCTYPE html><html><head><title>Youtube</title>"
                                          "<style>body{margin:0;color:red}p{padding:1px}</style></head>"
                                          "<body><div class=\"a\"><p>Hallo <b>Welt</b>, wie geht's?</p><br><img src=\"x.png\"></div>"
                                          "<script>var a=1,o={name:\"w+\",list:[1,2],deep:{x:1}};function f(x){if(x){return \"};\"}return 0;}</script>"
                                          "</body></html>")});
        EditorView *view = window.currentEditor();
        QTRY_VERIFY(view->structure()->tree() && !view->structure()->isPending());
        QStringList rows = view->rowsOfLine(0);
        // Indentation in levels instead of pixels. Inline elements (<b>, <br>, <img>) flow in the row;
        // short blocks without blocks inside stay in one row in JavaScript.
        const int level = qRound(view->rowsOfLine(0).at(2).section(QLatin1Char(':'), 0, 0).toDouble());
        QVERIFY(level > 0);
        for (QString &row : rows) {
            const int pixels = row.section(QLatin1Char(':'), 0, 0).toInt();
            row = QString::number(qRound(double(pixels) / level)) + QLatin1Char(':') + row.section(QLatin1Char(':'), 1);
        }
        QCOMPARE(rows, (QStringList{"0:<!DOCTYPE html>", "0:<html>", "1:<head>", "2:<title>Youtube</title>", "2:<style>",
                                    "3:body{", "4:margin:0;", "4:color:red", "3:}", "3:p{", "4:padding:1px", "3:}", "2:</style>",
                                    "1:</head>", "1:<body>", "2:<div class=\"a\">", "3:<p>Hallo <b>Welt</b>, wie geht's?</p>",
                                    "3:<br><img src=\"x.png\">", "2:</div>", "2:<script>", "3:var a=1,o={", "4:name:\"w+\",",
                                    "4:list:[1,2],", "4:deep:{x:1}", "3:};", "3:function f(x){", "4:if(x){return \"};\"}",
                                    "4:return 0;", "3:}", "2:</script>", "1:</body>",
                                    "0:</html>"}));
        // Raw view: one row.
        window.findChild<QAction *>("toggleAutoFormat")->trigger();
        QCOMPARE(view->rowCountOfLine(0), 1);
    }

    // Writes a picture to $WPLUS_SCREENSHOT (for looking at it by hand).
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("WPLUS_SCREENSHOT is not set");
        Editor editor("{\"name\":\"w+\",\"version\":1.2,\"tags\":[\"json\",\"editor\"],\"empty\":{},"
                      "\"users\":[{\"id\":1,\"ok\":true},{\"id\":2,\"ok\":false}]}\n{\"second\":\"line\"}\n");
        editor.view->resize(460, 420);
        QTRY_VERIFY(editor.view->structure()->tree());
        editor.view->setSelection(40, 40);
        QVERIFY(editor.view->grab().save(target));
    }
};

QTEST_MAIN(TestAutoFormat)
#include "tst_autoformat.moc"
