#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "editor/FormatRegistry.h"
#include "plugins/JsonPlugin.h"

#include <QLabel>
#include <QSettings>
#include <QSignalSpy>
#include <QTabWidget>
#include <QToolButton>
#include <QtTest>

using namespace wplus;

namespace {

StructureTree parse(const QByteArray &text)
{
    const std::atomic_bool cancelled = false;
    return JsonFormat().analyze(text, cancelled);
}

// "offset:length:message" of every error, for readable comparisons.
QStringList errors(const QByteArray &text)
{
    QStringList list;
    for (const SyntaxError &error : parse(text).errors)
        list << QStringLiteral("%1:%2:%3").arg(error.offset).arg(error.length).arg(error.message);
    return list;
}

QString kinds(const QByteArray &line)
{
    std::vector<Token> tokens;
    std::unique_ptr<SyntaxHighlighter>(JsonFormat().createHighlighter())->highlightLine(line, tokens);
    static const char *names[] = {"plain", "key", "string", "number", "bool", "null", "bracket", "punct",
                                  "comment", "section", "tag", "attr", "invalid"};
    QStringList list;
    for (const Token &token : tokens)
        list << QString::fromLatin1(line.mid(token.start, token.length)) + QLatin1Char('=') + QLatin1String(names[int(token.kind)]);
    return list.join(QLatin1Char(' '));
}

} // namespace

class TestJson : public QObject
{
    Q_OBJECT

private slots:
    void highlightsTokenKinds()
    {
        QCOMPARE(kinds("  \"id\": 12, \"name\": \"x y\", \"ok\": true, \"n\": null, \"list\": [-1.5e3]"),
                 QStringLiteral("\"id\"=key :=punct 12=number ,=punct \"name\"=key :=punct \"x y\"=string ,=punct "
                                "\"ok\"=key :=punct true=bool ,=punct \"n\"=key :=punct null=null ,=punct "
                                "\"list\"=key :=punct [=bracket -1.5e3=number ]=bracket"));
        QCOMPARE(kinds("{\"a\\\"b\" : 'single', bad}"),
                 QStringLiteral("{=bracket \"a\\\"b\"=key :=punct 'single'=invalid ,=punct bad=invalid }=bracket"));
        QCOMPARE(kinds("\"open string"), QStringLiteral("\"open string=string"));
    }

    void buildsTheStructureTree()
    {
        const QByteArray text = "{\"users\": [{\"id\": 1}, {\"id\": 2, \"tags\": []}], \"ok\": true}";
        const StructureTree tree = parse(text);
        QVERIFY(tree.errors.empty());
        QCOMPARE(tree.nodes.size(), size_t(8));
        const StructureNode &root = tree.nodes[0];
        QCOMPARE(root.kind, StructureNode::Kind::Object);
        QCOMPARE(root.start, 0);
        QCOMPARE(root.end, text.size());
        QCOMPARE(root.childCount, 2);
        const StructureNode &users = tree.nodes[1];
        QCOMPARE(users.kind, StructureNode::Kind::Array);
        QCOMPARE(text.mid(users.nameStart, users.nameLength), QByteArray("users"));
        QCOMPARE(users.childCount, 2);
        QCOMPARE(users.depth, 1);
        QCOMPARE(text.mid(users.start, users.end - users.start), QByteArray("[{\"id\": 1}, {\"id\": 2, \"tags\": []}]"));
        const StructureNode &tags = tree.nodes[6];
        QCOMPARE(tags.kind, StructureNode::Kind::Array);
        QCOMPARE(tags.depth, 3);
        QCOMPARE(tags.childCount, 0);
        QCOMPARE(tree.nodes[7].kind, StructureNode::Kind::Scalar); // true
        QCOMPARE(tree.nodes[7].parent, 0);
        QCOMPARE(tree.nodes[7].index, 1);
    }

    void reportsErrorsWhereSomethingIsMissing()
    {
        QCOMPARE(errors("{\"a\": 1 \"b\": 2}"), QStringList{"7:0:Missing comma"});
        QCOMPARE(errors("{\"a\" 1}"), QStringList{"4:0:Missing colon"});
        QCOMPARE(errors("{\"a\": [1, 2}"), QStringList{"11:0:Missing ]"});
        QCOMPARE(errors("{\"a\": 1"), QStringList{"7:0:Missing }"});
        QCOMPARE(errors("{\"a\": }"), QStringList{"5:0:Value expected"});
        QCOMPARE(errors("[1, 2,]"), QStringList{"5:1:Trailing comma: no value follows"});
    }

    void reportsInvalidText()
    {
        QCOMPARE(errors("{a: 1}"), QStringList{"1:1:Keys must be in double quotes"});
        QCOMPARE(errors("[\"x\", 'y']"), QStringList{"6:3:Strings must be in double quotes"});
        QCOMPARE(errors("[\"open\n]"), QStringList{"1:5:Unterminated string: the closing quote is missing"});
        QCOMPARE(errors("[1] // note"), QStringList{"4:7:Comments are not allowed in JSON"});
        QCOMPARE(errors("[01, 1.]"), (QStringList{"1:2:Invalid number", "5:2:Invalid number"}));
        QCOMPARE(errors("{} {}"), QStringList{"3:2:Unexpected text after the end of the JSON value"});
        QCOMPARE(errors("[yes]"), QStringList{"1:3:Strings must be in double quotes"});
        QVERIFY(errors("").isEmpty());
        QVERIFY(errors("  \n ").isEmpty());
        QVERIFY(errors("{\"a\": [1, 2.5e-3, -0, true, false, null, \"\\\"q\\\"\"], \"b\": {}}").isEmpty());
    }

    void deepNestingAndGarbageDoNotCrash()
    {
        const StructureTree deep = parse(QByteArray(200000, '['));
        QCOMPARE(deep.nodes.size(), size_t(200000));
        QCOMPARE(deep.errors.size(), size_t(JsonFormat::kMaxErrors)); // capped
        QRandomGenerator rng(7);
        for (int i = 0; i < 200; ++i) {
            QByteArray text;
            for (int j = 0; j < 60; ++j)
                text += "{}[]\",: a1-\n\\/*'"[rng.bounded(17)];
            const StructureTree tree = parse(text);
            for (const StructureNode &node : tree.nodes)
                QVERIFY(node.start <= node.end && node.end <= text.size());
        }
    }

    void detectsJsonFiles()
    {
        const JsonFormat json;
        QCOMPARE(json.detect("a/data.json", ""), 100);
        QCOMPARE(json.detect("x.GeoJSON", ""), 100);
        QCOMPARE(json.detect("app.conf", "\n  {\n  \"port\": 80 }"), 60);
        QCOMPARE(json.detect("app.conf", "[1, 2]"), 60);
        QCOMPARE(json.detect("app.conf", "[section]\nkey=value"), 0);
        QCOMPARE(json.detect("notes.txt", "{\"a\": 1}"), 0);
    }

    void pathOfANode()
    {
        const QByteArray text = "{\"users\": [{\"name\": \"x\"}, {\"first name\": \"y\"}]}";
        const StructureTree tree = parse(text);
        const auto read = [&](qint64 offset, qint64 length) { return text.mid(offset, length); };
        const JsonFormat json;
        QCOMPARE(json.path(tree, 0, read), QStringLiteral("$"));
        QCOMPARE(json.path(tree, 3, read), QStringLiteral("$.users[0].name"));
        QCOMPARE(json.path(tree, 5, read), QStringLiteral("$.users[1]['first name']"));
    }

    void documentStructureFollowsTheText()
    {
        Document document;
        document.insert(0, "{\"a\": [1, 2], \"b\": {\"c\": 3}}");
        EditorView view(&document);
        JsonFormat json;
        QSignalSpy changed(view.structure(), &DocumentStructure::structureChanged);
        view.setFormat(&json);
        QTRY_VERIFY(view.structure()->tree() && !view.structure()->isPending());
        DocumentStructure *structure = view.structure();

        QCOMPARE(structure->containerAt(0), 0);  // before "{": the object
        QCOMPARE(structure->containerAt(6), 1);  // before "[": the array
        QCOMPARE(structure->containerAt(12), 0); // after "]": back in the object
        QCOMPARE(structure->bracketDepth(6), 1);
        QCOMPARE(structure->bracketDepth(11), 1);
        QCOMPARE(structure->bracketDepth(1), -1);
        QCOMPARE(structure->pathAt(10), QStringLiteral("$.a[1]"));
        QCOMPARE(structure->pathAt(25), QStringLiteral("$.b.c"));
        QVERIFY(structure->errorsIn(0, document.size()).empty());

        document.insert(11, " 3"); // [1, 2 3] -> missing comma
        QVERIFY(structure->isPending());
        QTRY_VERIFY(!structure->isPending());
        const auto found = structure->errorsIn(0, document.size());
        QCOMPARE(found.size(), size_t(1));
        QCOMPARE(found[0]->offset, 11);
        QCOMPARE(found[0]->length, 0);
        QVERIFY(!view.grab().isNull()); // paints errors and the block without crashing
    }

    // Writes a picture of the highlighting to $WPLUS_SCREENSHOT (for looking at it by hand).
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("WPLUS_SCREENSHOT is not set");
        Document document;
        document.insert(0, "{\n  \"users\": [\n    {\"id\": 1, \"name\": \"first\", \"active\": true},\n"
                           "    {\"id\": 2 \"name\": \"second\", \"score\": -1.5e3},\n"
                           "    {\"id\": 3, \"name\": null, tags: []}\n  ],\n  \"count\": 3\n}\n");
        EditorView view(&document);
        view.resize(760, 260);
        JsonFormat json;
        view.setFormat(&json);
        QTRY_VERIFY(view.structure()->tree() && !view.structure()->isPending());
        view.setSelection(40, 40); // inside the first object
        QVERIFY(view.grab().save(target));
    }

    void largeDocumentsGetNoTree()
    {
        Document document;
        document.insert(0, "[" + QByteArray(DocumentStructure::kMaxAnalyzedSize, ' ') + "]");
        EditorView view(&document);
        JsonFormat json;
        view.setFormat(&json);
        QTest::qWait(50);
        QVERIFY(!view.structure()->tree());
        QVERIFY(!view.grab().isNull()); // highlighting still works line by line
    }

    void windowShowsTheFormatAndThePath()
    {
        QTemporaryDir dir;
        const QString path = test::writeFile(dir, "data.json", "{\"users\": [{\"name\": \"x\"}]}");
        const QString text = test::writeFile(dir, "notes.txt", "{}");
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.openFiles({path});
        auto *view = window.currentEditor();
        QVERIFY(view->format());
        QCOMPARE(window.findChild<QLabel *>("formatLabel")->text(), QStringLiteral("JSON"));

        QTRY_VERIFY(view->structure()->tree());
        view->setSelection(21, 21); // inside "x"
        auto *pathButton = window.findChild<QToolButton *>("structurePath");
        QCOMPARE(pathButton->text(), QStringLiteral("$.users[0].name"));
        view->setSelection(12, 12); // before the object in the array
        QVERIFY(pathButton->text().startsWith(QStringLiteral("$.users[0]")));
        QVERIFY(pathButton->text().contains(QStringLiteral("1")));

        window.openFiles({text});
        QCOMPARE(window.findChild<QLabel *>("formatLabel")->text(), QStringLiteral("Plain text"));
    }
};

QTEST_MAIN(TestJson)
#include "tst_json.moc"
