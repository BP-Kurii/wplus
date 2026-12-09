// The YAML format plugin: highlighting, the structure from the indentation
// (paths, folding), errors, Auto-Sign, key suggestions and the grey preview of the next
// entry in a list.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "editor/CompletionPopup.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "plugins/YamlPlugin.h"

#include <QLabel>
#include <QSettings>
#include <QTabWidget>
#include <QToolButton>
#include <QtTest>

using namespace wplus;

namespace {

QString kinds(const QByteArray &line)
{
    std::vector<Token> tokens;
    std::unique_ptr<SyntaxHighlighter>(YamlFormat().createHighlighter())->highlightLine(line, tokens);
    static const char *names[] = {"plain",   "key",     "string", "number", "bool", "null",  "bracket", "punct", "comment",
                                  "section", "tag",     "attr",   "invalid", "heading", "link", "markup", "quote", "code"};
    QStringList list;
    for (const Token &token : tokens)
        list << QString::fromUtf8(line.mid(token.start, token.length)) + QLatin1Char('=') + QLatin1String(names[int(token.kind)]);
    return list.join(QLatin1Char(' '));
}

StructureTree parse(const QByteArray &text)
{
    const std::atomic_bool cancelled = false;
    return YamlFormat().analyze(text, cancelled);
}

// Every node as "path kind" (o object, a array, s scalar), in order.
QString outline(const QByteArray &text)
{
    const StructureTree tree = parse(text);
    const auto read = [&](qint64 offset, qint64 length) { return text.mid(offset, length); };
    QStringList list;
    for (size_t i = 0; i < tree.nodes.size(); ++i) {
        const char kind = tree.nodes[i].kind == StructureNode::Kind::Object  ? 'o'
                          : tree.nodes[i].kind == StructureNode::Kind::Array ? 'a'
                                                                             : 's';
        list << YamlFormat().path(tree, int(i), read) + QLatin1Char(' ') + QLatin1Char(kind);
    }
    return list.join(QStringLiteral(", "));
}

// The errors as "line:column message" (1-based).
QStringList errors(const QByteArray &text)
{
    QStringList list;
    for (const SyntaxError &error : parse(text).errors) {
        const qsizetype lineStart = text.first(error.offset).lastIndexOf('\n') + 1;
        list << QStringLiteral("%1:%2 %3")
                    .arg(text.first(error.offset).count('\n') + 1)
                    .arg(error.offset - lineStart + 1)
                    .arg(error.message);
    }
    return list;
}

const QByteArray kUsers = "users:\n"
                          "  - id: 1\n"
                          "    name: user 1\n"
                          "    active: true\n"
                          "  - id: 2\n"
                          "    name: user 2\n"
                          "    active: true\n";

struct Editor
{
    Document document;
    YamlFormat yaml;
    std::unique_ptr<EditorView> view;

    explicit Editor(const QByteArray &text, qint64 caret = -1)
    {
        document.insert(0, text);
        document.setLineEnding(Document::LineEnding::LF);
        view = std::make_unique<EditorView>(&document);
        EditorSettings settings;
        settings.autoFormat = false;
        view->setSettings(settings);
        view->setFormat(&yaml);
        view->resize(600, 300);
        view->show();
        QTRY_VERIFY(view->structure()->tree() && !view->structure()->isPending());
        view->setFocus();
        caret = caret < 0 ? document.size() : caret;
        view->setSelection(caret, caret);
    }
    QByteArray text() const { return document.read(0, document.size()); }
    QByteArray withCaret() const
    {
        QByteArray result = text();
        return result.insert(view->caretPosition(), '|');
    }
};

} // namespace

class TestYaml : public QObject
{
    Q_OBJECT

private slots:
    void highlighting()
    {
        QCOMPARE(kinds("port: 8080 # the port"), QStringLiteral("port=key :=punct 8080=number # the port=comment"));
        QCOMPARE(kinds("  - name: Anna"), QStringLiteral("-=punct name=key :=punct Anna=string"));
        QCOMPARE(kinds("ok: true"), QStringLiteral("ok=key :=punct true=bool"));
        QCOMPARE(kinds("none: ~"), QStringLiteral("none=key :=punct ~=null"));
        QCOMPARE(kinds("\"quoted key\": 'it''s'"), QStringLiteral("\"quoted key\"=key :=punct 'it''s'=string"));
        QCOMPARE(kinds("url: http://x.org:80/a#b"), QStringLiteral("url=key :=punct http://x.org:80/a#b=string"));
        QCOMPARE(kinds("pool: { min: 1, max: 10 }"),
                 QStringLiteral("pool=key :=punct {=bracket min=key :=punct 1=number ,=punct max=key :=punct "
                                "10=number }=bracket"));
        QCOMPARE(kinds("roles: [admin, dev]"), QStringLiteral("roles=key :=punct [=bracket admin=string ,=punct dev=string ]=bracket"));
        QCOMPARE(kinds("base: &base"), QStringLiteral("base=key :=punct &base=attr"));
        QCOMPARE(kinds("  <<: *base"), QStringLiteral("<<=key :=punct *base=attr"));
        QCOMPARE(kinds("text: |-"), QStringLiteral("text=key :=punct |-=punct"));
        QCOMPARE(kinds("date: !!str 2024-01-01"), QStringLiteral("date=key :=punct !!str=tag 2024-01-01=string"));
        QCOMPARE(kinds("--- # second"), QStringLiteral("---=markup # second=comment"));
        QCOMPARE(kinds("hex: 0x1F"), QStringLiteral("hex=key :=punct 0x1F=number"));
    }

    void detection()
    {
        const YamlFormat yaml;
        QCOMPARE(yaml.detect(QStringLiteral("a.yaml"), ""), 100);
        QCOMPARE(yaml.detect(QStringLiteral("b.YML"), ""), 100);
        QVERIFY(yaml.detect(QStringLiteral("c.conf"), "%YAML 1.2\n---\n") > 50);
        QCOMPARE(yaml.detect(QStringLiteral("d.txt"), "hello"), 0);
    }

    void structureFromIndentation()
    {
        QCOMPARE(outline(kUsers), QStringLiteral("$ o, $.users a, $.users[0] o, $.users[0].id s, $.users[0].name s, "
                                                 "$.users[0].active s, $.users[1] o, $.users[1].id s, $.users[1].name s, "
                                                 "$.users[1].active s"));
        // A list at the same indentation as its key, flow collections, a block scalar.
        QCOMPARE(outline("list:\n- a\n- b\nnext: {x: 1, y: [2, 3]}\ntext: |\n  line one\n  key: no\nend: 1\n"),
                 QStringLiteral("$ o, $.list a, $.list[0] s, $.list[1] s, $.next o, $.next.x s, $.next.y a, "
                                "$.next.y[0] s, $.next.y[1] s, $.text s, $.end s"));
        QCOMPARE(outline("- - a\n  - b\n- c\n"), QStringLiteral("$ a, $[0] a, $[0][0] s, $[0][1] s, $[1] s"));
        // Several documents.
        QCOMPARE(outline("a: 1\n---\nb: 2\n...\n"), QStringLiteral("$ o, $.a s, $ o, $.b s"));
        // A plain value over several lines.
        QCOMPARE(outline("a: one\n  two\nb: 2\n"), QStringLiteral("$ o, $.a s, $.b s"));
        QVERIFY(errors("a: one\n  two\nb: 2\n").isEmpty());
    }

    void nodeRangesAndFolding()
    {
        const QByteArray text = "server:\n  host: x\n  port: 1\n\nusers:\n  - id: 1\n    n: a\n  - id: 2\ntext: >\n  folded\n  more\n";
        const StructureTree tree = parse(text);
        QVERIFY(tree.errors.empty());
        const auto slice = [&](size_t i) { return text.mid(tree.nodes[i].start, tree.nodes[i].end - tree.nodes[i].start); };
        QCOMPARE(slice(1), QByteArray("server:\n  host: x\n  port: 1"));
        QCOMPARE(slice(5), QByteArray("- id: 1\n    n: a"));
        QCOMPARE(slice(10), QByteArray("text: >\n  folded\n  more"));
        QCOMPARE(DocumentStructure::computeFoldRegions(tree, text),
                 (std::vector<FoldRegion>{{0, 2}, {4, 7}, {5, 6}, {8, 10}}));
        // The block scalar is drawn as a string, whatever it looks like.
        QCOMPARE(tree.ranges.size(), size_t(1));
        QCOMPARE(text.mid(tree.ranges[0].start, tree.ranges[0].end - tree.ranges[0].start), QByteArray("  folded\n  more"));
    }

    void errorsAreFound()
    {
        QCOMPARE(errors("a:\n\tb: 1\n"), QStringList{QStringLiteral("2:1 Tabs cannot be used for indentation in YAML")});
        QCOMPARE(errors("a:\n    b: 1\n  c: 2\n"), QStringList{QStringLiteral("3:3 The indentation does not match any level above")});
        QCOMPARE(errors("a: 1\n  b: 2\n"), QStringList{QStringLiteral("2:3 The indentation does not match any level above")});
        QCOMPARE(errors("a: 1\na: 2\n"), QStringList{QStringLiteral("2:1 The key \"a\" is already used here")});
        QCOMPARE(errors("a: 1\n- b\n"), QStringList{QStringLiteral("2:1 A list item cannot stand between the keys of a mapping")});
        QCOMPARE(errors("- a\nb: 1\n"), QStringList{QStringLiteral("2:1 A key cannot stand between the items of a list")});
        QCOMPARE(errors("a: [1, 2\nb: 3\n"), QStringList{QStringLiteral("2:5 \"]\" is missing")});
        QCOMPARE(errors("a: \"open\nb: 1\n"), QStringList{QStringLiteral("1:9 The string is not closed")});
        QCOMPARE(errors("a: 1\njust text\n"), QStringList{QStringLiteral("2:1 Expected a key (key: value)")});
        // The same keys in different documents and mappings are fine.
        QVERIFY(errors("a: 1\nb:\n  a: 2\n---\na: 3\n").isEmpty());
        // The sample file has none.
        QVERIFY(errors(test::readFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/samples/yaml/config.yaml"))).isEmpty());
    }

    void autoSign()
    {
        Editor editor("server:", 7);
        QTest::keyClick(editor.view.get(), Qt::Key_Return); // deeper after "key:"
        QCOMPARE(editor.withCaret(), QByteArray("server:\n  |"));
        QTest::keyClicks(editor.view.get(), "host:");
        QCOMPARE(editor.withCaret(), QByteArray("server:\n  host: |"));
        QTest::keyClicks(editor.view.get(), "[a");
        QCOMPARE(editor.withCaret(), QByteArray("server:\n  host: [a|]"));
        QTest::keyClicks(editor.view.get(), "]");
        QCOMPARE(editor.withCaret(), QByteArray("server:\n  host: [a]|"));
        QTest::keyClick(editor.view.get(), Qt::Key_Return); // the same level
        QCOMPARE(editor.withCaret(), QByteArray("server:\n  host: [a]\n  |"));
        QTest::keyClicks(editor.view.get(), "list:");
        QTest::keyClick(editor.view.get(), Qt::Key_Return);
        QTest::keyClicks(editor.view.get(), "- one");
        QTest::keyClick(editor.view.get(), Qt::Key_Return); // a list of values goes on
        QCOMPARE(editor.withCaret(), QByteArray("server:\n  host: [a]\n  list: \n    - one\n    - |"));
        QTest::keyClick(editor.view.get(), Qt::Key_Return); // an empty item ends it
        QCOMPARE(editor.withCaret(), QByteArray("server:\n  host: [a]\n  list: \n    - one\n    |"));
    }

    void entriesGoOnWithTheirNextKey()
    {
        Editor editor("- id: 1", 7);
        QTest::keyClick(editor.view.get(), Qt::Key_Return);
        QCOMPARE(editor.withCaret(), QByteArray("- id: 1\n  |"));
        Editor text("text: |", 7);
        QTest::keyClick(text.view.get(), Qt::Key_Return);
        QCOMPARE(text.withCaret(), QByteArray("text: |\n  |"));
    }

    void keySuggestions()
    {
        Editor editor(kUsers + "  - id: 3\n    ");
        QTest::keyClick(editor.view.get(), Qt::Key_Space, Qt::ControlModifier);
        QTRY_VERIFY(editor.view->isCompletionVisible());
        QCOMPARE(editor.view->completionPopup()->label(0), QStringLiteral("name")); // id is there already
        QCOMPARE(editor.view->completionPopup()->detail(0), QStringLiteral("in 2 of 2 entries"));
        QCOMPARE(editor.view->completionPopup()->label(1), QStringLiteral("active"));
        QTest::keyClicks(editor.view.get(), "ac");
        QTRY_COMPARE(editor.view->completionPopup()->label(0), QStringLiteral("active"));
        QTest::keyClick(editor.view.get(), Qt::Key_Return);
        QVERIFY(editor.text().endsWith("  - id: 3\n    active: "));
    }

    void previewOfTheNextEntry()
    {
        Editor editor(kUsers + "  ");
        QTest::keyClicks(editor.view.get(), "- ");
        QTRY_COMPARE(editor.view->inlineSuggestion(), QStringLiteral("id: 3")); // 1, 2 -> 3
        QTest::keyClick(editor.view.get(), Qt::Key_Tab);
        QVERIFY(editor.text().endsWith("  - id: 3"));
        QTest::keyClick(editor.view.get(), Qt::Key_Return);
        QCOMPARE(editor.withCaret().right(15), QByteArray("  - id: 3\n    |"));
        QTRY_COMPARE(editor.view->inlineSuggestion(), QStringLiteral("name: user 3"));
        QTest::keyClick(editor.view.get(), Qt::Key_Tab);
        QTest::keyClick(editor.view.get(), Qt::Key_Return);
        QTRY_COMPARE(editor.view->inlineSuggestion(), QStringLiteral("active: true"));
    }

    void windowShowsThePath()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "app.yaml", kUsers)});
        auto *view = window.currentEditor();
        QCOMPARE(window.findChild<QLabel *>("formatLabel")->text(), QStringLiteral("YAML"));
        QTRY_VERIFY(view->structure()->tree());
        view->setSelection(kUsers.indexOf("user 2") + 2, kUsers.indexOf("user 2") + 2);
        QCOMPARE(window.findChild<QToolButton *>("structurePath")->text(), QStringLiteral("$.users[1].name"));
    }
};

QTEST_MAIN(TestYaml)
#include "tst_yaml.moc"
