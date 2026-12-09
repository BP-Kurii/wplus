// The XML and HTML formats: highlighting, the element tree with XPath paths,
// errors (strict for XML, lenient for HTML), display formatting, Auto-Sign, completion
// and the grey preview of the next attribute.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "editor/CompletionPopup.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "plugins/XmlPlugin.h"

#include <QLabel>
#include <QSettings>
#include <QTabWidget>
#include <QToolButton>
#include <QtTest>

using namespace wplus;

namespace {

QString kinds(const QByteArray &line, bool html = false)
{
    std::vector<Token> tokens;
    std::unique_ptr<SyntaxHighlighter>(XmlFormat(html).createHighlighter())->highlightLine(line, tokens);
    static const char *names[] = {"plain",   "key", "string", "number", "bool", "null",   "bracket", "punct", "comment",
                                  "section", "tag", "attr",   "invalid", "heading", "link", "markup", "quote", "code"};
    QStringList list;
    for (const Token &token : tokens)
        list << QString::fromUtf8(line.mid(token.start, token.length)) + QLatin1Char('=') + QLatin1String(names[int(token.kind)]);
    return list.join(QLatin1Char(' '));
}

StructureTree parse(const QByteArray &text, bool html = false)
{
    const std::atomic_bool cancelled = false;
    return XmlFormat(html).analyze(text, cancelled);
}

QString outline(const QByteArray &text, bool html = false)
{
    const StructureTree tree = parse(text, html);
    const auto read = [&](qint64 offset, qint64 length) { return text.mid(offset, length); };
    QStringList list;
    for (size_t i = 0; i < tree.nodes.size(); ++i)
        list << XmlFormat(html).path(tree, int(i), read);
    return list.join(QStringLiteral(", "));
}

QStringList errors(const QByteArray &text, bool html = false)
{
    QStringList list;
    for (const SyntaxError &error : parse(text, html).errors) {
        const qsizetype lineStart = text.first(error.offset).lastIndexOf('\n') + 1;
        list << QStringLiteral("%1:%2 %3")
                    .arg(text.first(error.offset).count('\n') + 1)
                    .arg(error.offset - lineStart + 1)
                    .arg(error.message);
    }
    return list;
}

// The rows display formatting makes of a line: "depth:text".
QStringList rows(const QByteArray &line)
{
    std::vector<LineBreak> breaks;
    XmlFormat(false).formatLine(line, {}, breaks);
    QStringList list;
    qsizetype start = 0;
    int depth = 0;
    for (const LineBreak &lineBreak : breaks) {
        list << QStringLiteral("%1:%2").arg(depth).arg(QString::fromUtf8(line.mid(start, lineBreak.offset - start)));
        start = lineBreak.offset;
        depth = lineBreak.depth;
    }
    list << QStringLiteral("%1:%2").arg(depth).arg(QString::fromUtf8(line.mid(start)));
    return list;
}

struct Editor
{
    Document document;
    XmlFormat format;
    std::unique_ptr<EditorView> view;

    explicit Editor(const QByteArray &text, bool html = false)
        : format(html)
    {
        document.insert(0, text);
        document.setLineEnding(Document::LineEnding::LF);
        view = std::make_unique<EditorView>(&document);
        EditorSettings settings;
        settings.autoFormat = false;
        view->setSettings(settings);
        view->setFormat(&format);
        view->resize(600, 300);
        view->show();
        QTRY_VERIFY(view->structure()->tree() && !view->structure()->isPending());
        view->setFocus();
        view->setSelection(document.size(), document.size());
    }
    QByteArray withCaret() const
    {
        QByteArray result = document.read(0, document.size());
        return result.insert(view->caretPosition(), '|');
    }
    void type(const QString &text) { QTest::keyClicks(view.get(), text); }
};

const QByteArray kItems = "<list>\n"
                          "  <item id=\"a1\" kind=\"x\"/>\n"
                          "  <item id=\"a2\" kind=\"x\"/>\n"
                          "  ";

} // namespace

class TestXml : public QObject
{
    Q_OBJECT

private slots:
    void highlighting()
    {
        QCOMPARE(kinds("<book id=\"b1\">Text &amp; more</book>"),
                 QStringLiteral("<=punct book=tag id=attr ==punct \"b1\"=string >=punct &amp;=number </=punct book=tag >=punct"));
        QCOMPARE(kinds("<empty/> <!-- note -->"), QStringLiteral("<=punct empty=tag />=punct <!-- note -->=comment"));
        QCOMPARE(kinds("<?xml version=\"1.0\"?>"),
                 QStringLiteral("<?=punct xml=tag version=attr ==punct \"1.0\"=string ?>=punct"));
        QCOMPARE(kinds("<x:note><![CDATA[a < b]]></x:note>"),
                 QStringLiteral("<=punct x:note=tag >=punct <![CDATA[=punct a < b=string ]]>=punct </=punct x:note=tag >=punct"));
        // A tag over several lines: the attribute lines.
        QCOMPARE(kinds("    Include=\"a.cpp\" />"), QStringLiteral("Include=attr ==punct \"a.cpp\"=string />=punct"));
        QCOMPARE(kinds("<input type=checkbox checked>", true),
                 QStringLiteral("<=punct input=tag type=attr ==punct checkbox=string checked=attr >=punct"));
        QCOMPARE(kinds("1 < 2 and 3 > 2"), QString());
    }

    void detection()
    {
        const XmlFormat xml(false);
        const XmlFormat html(true);
        QCOMPARE(xml.detect(QStringLiteral("a.xml"), ""), 100);
        QCOMPARE(xml.detect(QStringLiteral("App.csproj"), ""), 100);
        QCOMPARE(xml.detect(QStringLiteral("x.svg"), ""), 100);
        QVERIFY(xml.detect(QStringLiteral("app.conf"), "<?xml version=\"1.0\"?>\n<config/>") > 50);
        QVERIFY(xml.detect(QStringLiteral("app.conf"), "<config>\n</config>") > 0);
        QCOMPARE(xml.detect(QStringLiteral("a.txt"), "hello"), 0);
        QCOMPARE(html.detect(QStringLiteral("index.HTML"), ""), 100);
        QVERIFY(html.detect(QStringLiteral("page"), "<!DOCTYPE html>\n<html>") > 90);
        QCOMPARE(html.detect(QStringLiteral("a.xml"), "<?xml?>"), 0);
    }

    void elementsAndXPath()
    {
        QCOMPARE(outline("<catalog version=\"2\">\n  <book id=\"b1\"><title>A</title></book>\n  <book id=\"b2\"/>\n  <note/>\n</catalog>"),
                 QStringLiteral("/catalog, /catalog/@version, /catalog/book[1], /catalog/book[1]/@id, /catalog/book[1]/title, "
                                "/catalog/book[2], /catalog/book[2]/@id, /catalog/note"));
        const QByteArray text = "<a>\n  <b>\n    x\n  </b>\n</a>\n";
        const StructureTree tree = parse(text);
        QVERIFY(tree.errors.empty());
        QCOMPARE(text.mid(tree.nodes[1].start, tree.nodes[1].end - tree.nodes[1].start), QByteArray("<b>\n    x\n  </b>"));
        QCOMPARE(DocumentStructure::computeFoldRegions(tree, text), (std::vector<FoldRegion>{{0, 4}, {1, 3}}));
        // HTML: optional end tags, void elements, names in any case.
        QCOMPARE(outline("<UL><li>a<li>b</ul><BR><p>x", true),
                 QStringLiteral("/UL, /UL/li[1], /UL/li[2], /BR, /p"));
    }

    void xmlErrors()
    {
        QCOMPARE(errors("<a><b></a>"), QStringList{QStringLiteral("1:7 </b> is missing")});
        QCOMPARE(errors("<a>"), QStringList{QStringLiteral("1:2 The element <a> is not closed")});
        QCOMPARE(errors("<a></b></a>"), QStringList{QStringLiteral("1:6 </b> has no start tag")});
        QCOMPARE(errors("<a x=1/>"), QStringList{QStringLiteral("1:6 Attribute values must be in quotes in XML")});
        QCOMPARE(errors("<a x/>"), QStringList{QStringLiteral("1:5 The attribute needs a value: =\"...\"")});
        QCOMPARE(errors("<a x=\"1\" x=\"2\"/>"), QStringList{QStringLiteral("1:10 The attribute \"x\" is used twice")});
        QCOMPARE(errors("<a/><b/>"), QStringList{QStringLiteral("1:6 XML allows only one root element")});
        QCOMPARE(errors("<a>&</a>"), QStringList{QStringLiteral("1:4 A bare & is not allowed in XML: write &amp;")});
        QCOMPARE(errors("<a>1 < 2</a>"), QStringList{QStringLiteral("1:6 A bare < is not allowed in XML: write &lt;")});
        QVERIFY(errors("<a><!-- open").contains(QStringLiteral("1:4 The comment is not closed")));
        QVERIFY(errors("<a\n<b/>").contains(QStringLiteral("1:3 The tag is not closed: \">\" is missing")));
        QVERIFY(errors("<a>&lt;&#228;&#x00FC;</a>").isEmpty());
        QVERIFY(errors(test::readFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/samples/xml/sample.xml"))).isEmpty());
    }

    void htmlIsLenient()
    {
        QVERIFY(errors(test::readFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/samples/xml/page.html")), true).isEmpty());
        QVERIFY(errors("<p>a<p>b<ul><li>x<li>y</ul><img src=a.png><br/></br>", true).isEmpty());
        QCOMPARE(errors("<div><span></div>", true), QStringList{QStringLiteral("1:12 </span> is missing")});
        QCOMPARE(errors("<b>x", true), QStringList{QStringLiteral("1:2 The element <b> is not closed")});
        // Scripts are text: "<" and "</div>" inside them are no markup.
        const QByteArray page = "<script>\nif (a < b) x = '</div>';\n</script>";
        const StructureTree tree = parse(page, true);
        QVERIFY(tree.errors.empty());
        QCOMPARE(tree.ranges.size(), size_t(1));
        QCOMPARE(page.mid(tree.ranges[0].start, tree.ranges[0].end - tree.ranges[0].start),
                 QByteArray("\nif (a < b) x = '</div>';\n"));
    }

    void multiLineCommentsAreRanges()
    {
        const QByteArray text = "<a>\n<!-- one\n<b>two</b>\n-->\n</a>";
        const StructureTree tree = parse(text);
        QCOMPARE(tree.nodes.size(), size_t(1)); // no <b> inside the comment
        QCOMPARE(tree.ranges.size(), size_t(1));
        QCOMPARE(tree.ranges[0].kind, TokenKind::Comment);
    }

    void displayFormatting()
    {
        const QByteArray line = "<root><item id=\"1\">first</item><item id=\"2\"><b>x</b> and text</item><group><x/></group></root>";
        QVERIFY(line.size() >= 80);
        QCOMPARE(rows(line), (QStringList{QStringLiteral("0:<root>"), QStringLiteral("1:<item id=\"1\">first</item>"),
                                          QStringLiteral("1:<item id=\"2\">"), QStringLiteral("2:<b>x</b> and text</item>"),
                                          QStringLiteral("1:<group>"), QStringLiteral("2:<x/>"), QStringLiteral("1:</group>"),
                                          QStringLiteral("0:</root>")}));
        QCOMPARE(rows("<a><b/></a>"), QStringList{QStringLiteral("0:<a><b/></a>")}); // short lines stay
    }

    void autoSign()
    {
        Editor editor("");
        editor.type("<book");
        editor.type(">");
        QCOMPARE(editor.withCaret(), QByteArray("<book>|</book>"));
        QTest::keyClick(editor.view.get(), Qt::Key_Return);
        QCOMPARE(editor.withCaret(), QByteArray("<book>\n    |\n</book>"));
        editor.type("<title lang");
        editor.type("=");
        QCOMPARE(editor.withCaret(), QByteArray("<book>\n    <title lang=\"|\"\n</book>"));
        editor.type("de\"");
        QCOMPARE(editor.withCaret(), QByteArray("<book>\n    <title lang=\"de\"|\n</book>")); // stepped over the quote
        editor.type("/>");
        QCOMPARE(editor.withCaret(), QByteArray("<book>\n    <title lang=\"de\"/>|\n</book>"));

        Editor html("", true);
        html.type("<br>");
        QCOMPARE(html.withCaret(), QByteArray("<br>|")); // no end tag for void elements
    }

    void elementAndEndTagCompletion()
    {
        Editor editor(kItems);
        editor.type("<it");
        QTRY_VERIFY(editor.view->isCompletionVisible());
        QCOMPARE(editor.view->completionPopup()->label(0), QStringLiteral("item"));
        QTest::keyClick(editor.view.get(), Qt::Key_Return);
        QVERIFY(editor.withCaret().endsWith("  <item|"));

        Editor closing("<a>\n  <b>x</b>\n");
        closing.type("</");
        QTRY_VERIFY(closing.view->isCompletionVisible());
        QCOMPARE(closing.view->completionPopup()->label(0), QStringLiteral("</a>"));
        QTest::keyClick(closing.view.get(), Qt::Key_Return);
        QCOMPARE(closing.withCaret(), QByteArray("<a>\n  <b>x</b>\n</a>|"));
    }

    void attributeCompletion()
    {
        Editor editor(kItems + "<item ");
        QTest::keyClick(editor.view.get(), Qt::Key_Space, Qt::ControlModifier);
        QTRY_VERIFY(editor.view->isCompletionVisible());
        QCOMPARE(editor.view->completionPopup()->label(0), QStringLiteral("id"));
        QCOMPARE(editor.view->completionPopup()->detail(0), QStringLiteral("on 2 of 2 <item>"));
        QTest::keyClick(editor.view.get(), Qt::Key_Return);
        QVERIFY(editor.withCaret().endsWith("<item id=\"|\""));

        Editor html("<img ", true);
        QTest::keyClick(html.view.get(), Qt::Key_Space, Qt::ControlModifier);
        QTRY_VERIFY(html.view->isCompletionVisible());
        QCOMPARE(html.view->completionPopup()->label(0), QStringLiteral("src"));
    }

    void previewOfTheNextAttribute()
    {
        Editor editor(kItems);
        editor.type("<item ");
        QTRY_COMPARE(editor.view->inlineSuggestion(), QStringLiteral("id=\"a3\"")); // a1, a2 -> a3
        QTest::keyClick(editor.view.get(), Qt::Key_Tab);
        QTRY_COMPARE(editor.view->inlineSuggestion(), QStringLiteral(" kind=\"x\""));
        QTest::keyClick(editor.view.get(), Qt::Key_Tab);
        QVERIFY(editor.withCaret().endsWith("<item id=\"a3\" kind=\"x\"|"));
    }

    void windowShowsTheXPath()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        const QByteArray text = test::readFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/samples/xml/sample.xml"));
        window.openFiles({test::writeFile(dir, "catalog.xml", text)});
        auto *view = window.currentEditor();
        QCOMPARE(window.findChild<QLabel *>("formatLabel")->text(), QStringLiteral("XML"));
        QTRY_VERIFY(view->structure()->tree());
        const qint64 b2 = text.indexOf("\"b2\"") + 2;
        view->setSelection(b2, b2);
        QCOMPARE(window.findChild<QToolButton *>("structurePath")->text(), QStringLiteral("/catalog/book[2]/@id"));
        const qint64 author = text.indexOf("Herman") + 2;
        view->setSelection(author, author);
        QCOMPARE(window.findChild<QToolButton *>("structurePath")->text(), QStringLiteral("/catalog/book[2]/author"));
    }
};

QTEST_MAIN(TestXml)
#include "tst_xml.moc"
