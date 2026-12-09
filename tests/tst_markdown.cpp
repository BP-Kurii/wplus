// Markdown, step 1: highlighting with styles, headings as sections,
// code blocks, lists that continue (and end) on Enter, links.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "plugins/MarkdownHtml.h"
#include "plugins/MarkdownPlugin.h"

#include <QSettings>
#include <QSignalSpy>
#include <QTabWidget>
#include <QToolButton>
#include <QCheckBox>
#include <QSpinBox>
#include <QtTest>

using namespace wplus;

namespace {

// "text=kind" with style letters: b(old) i(talic) s(trike) u(nderline) c(ode).
QString kinds(const QByteArray &line)
{
    std::vector<Token> tokens;
    std::unique_ptr<SyntaxHighlighter>(MarkdownFormat().createHighlighter())->highlightLine(line, tokens);
    static const char *names[] = {"plain", "key", "string", "number", "bool", "null", "bracket", "punct", "comment",
                                  "section", "tag", "attr", "invalid", "heading", "link", "markup", "quote", "code"};
    QStringList list;
    for (const Token &token : tokens) {
        QString style;
        if (token.style & StyleBold)
            style += 'b';
        if (token.style & StyleItalic)
            style += 'i';
        if (token.style & StyleStrikethrough)
            style += 's';
        if (token.style & StyleUnderline)
            style += 'u';
        if (token.style & StyleCode)
            style += 'c';
        list << QString::fromUtf8(line.mid(token.start, token.length)) + QLatin1Char('=')
                    + QLatin1String(names[int(token.kind)]) + (style.isEmpty() ? QString() : QLatin1Char('/') + style);
    }
    return list.join(QStringLiteral(" | "));
}

StructureTree parse(const QByteArray &text)
{
    const std::atomic_bool cancelled = false;
    return MarkdownFormat().analyze(text, cancelled);
}

struct Editor
{
    Document document;
    MarkdownFormat markdown;
    std::unique_ptr<EditorView> view;

    explicit Editor(const QByteArray &text)
    {
        document.insert(0, text);
        document.setLineEnding(Document::LineEnding::LF);
        view = std::make_unique<EditorView>(&document);
        EditorSettings settings;
        settings.autoFormat = false;
        view->setSettings(settings);
        view->setFormat(&markdown);
        view->resize(600, 300);
        view->setSelection(document.size(), document.size()); // at the end
    }
    QByteArray withCaret() const
    {
        QByteArray result = document.read(0, document.size());
        result.insert(view->caretPosition(), '|');
        return result;
    }
    void press(Qt::Key key, Qt::KeyboardModifiers modifiers = {}) { QTest::keyClick(view.get(), key, modifiers); }
    void type(const QString &text) { QTest::keyClicks(view.get(), text); }
};

} // namespace

class TestMarkdown : public QObject
{
    Q_OBJECT

private slots:
    // Extended Markdown: alerts, footnotes and simple HTML.
    void alertsAreColoredQuotes()
    {
        QCOMPARE(kinds("> [!NOTE]"), QStringLiteral(">=markup | [!=markup | NOTE=heading/b | ]=markup"));
        QCOMPARE(kinds("> [!nope]"), QStringLiteral(">=markup | [!nope]=quote/i"));
        const QByteArray text = "> [!WARNING]\n> careful\n\n> plain quote\n";
        const StructureTree tree = parse(text);
        QCOMPARE(tree.blocks.size(), size_t(2));
        QCOMPARE(tree.blocks[0].border, QColor::fromRgb(0xD4A72C));
        QCOMPARE(tree.blocks[1].border, MarkdownFormat::BlockStyle().quoteBorder);
    }

    void footnotesAreLinks()
    {
        QCOMPARE(kinds("see[^1]."), QStringLiteral("[=link | ^=markup | 1]=link"));
        MarkdownFormat markdown;
        const QByteArray line = "text [^note] more";
        QCOMPARE(markdown.linkAt(line, line.indexOf("note"))->target, QStringLiteral("#^note"));
        QVERIFY(!markdown.linkAt("[^note]: the text", 2)); // the definition itself
        const QByteArray text = "a[^note]\n\n[^note]: the text\n";
        const StructureTree tree = parse(text);
        QCOMPARE(tree.symbols.size(), size_t(1));
        QCOMPARE(tree.symbols[0].name, QStringLiteral("^note"));
        QCOMPARE(tree.symbols[0].offset, qint64(text.indexOf("[^note]:")));
    }

    void simpleHtml()
    {
        QCOMPARE(kinds("a<kbd>Ctrl</kbd>b<br>c<!-- x -->"),
                 QStringLiteral("<kbd>=markup | Ctrl=code/c | </kbd>=markup | <br>=markup | <!-- x -->=comment"));
    }

    // <details>/<summary>: tags are markup, the summary is the bold title; the block
    // is a node of the tree (folding, path) named by its summary.
    void detailsBlocks()
    {
        QCOMPARE(kinds("<details open>"), QStringLiteral("<details open>=markup"));
        QCOMPARE(kinds("<summary>More *info*</summary>"),
                 QStringLiteral("<summary>=markup | More =heading/b | *=markup | info=heading/bi | *=markup | </summary>=markup"));
        QCOMPARE(kinds("</details>"), QStringLiteral("</details>=markup"));
        QCOMPARE(kinds("<detailsx>"), QString()); // another tag

        const QByteArray text = "# Doc\n\n<details>\n<summary>Outer</summary>\n\ntext\n\n<details><summary>Inner</summary>\nx\n</details>\n\n</details>\n\n## Next\n";
        const StructureTree tree = parse(text);
        std::vector<const StructureNode *> details;
        for (const StructureNode &node : tree.nodes)
            if (node.kind == StructureNode::Kind::Element)
                details.push_back(&node);
        QCOMPARE(details.size(), size_t(2));
        QCOMPARE(details[0]->start, qint64(text.indexOf("<details>")));
        QCOMPARE(details[0]->end, qint64(text.lastIndexOf("</details>") + 10));
        QVERIFY(details[0]->closed);
        QCOMPARE(text.mid(details[0]->nameStart, details[0]->nameLength), QByteArray("Outer"));
        QCOMPARE(tree.nodes[size_t(details[0]->parent)].kind, StructureNode::Kind::Section); // inside "# Doc"
        QCOMPARE(&tree.nodes[size_t(details[1]->parent)], details[0]);
        QCOMPARE(details[1]->end, qint64(text.indexOf("</details>") + 10));
        QVERIFY(tree.errors.empty());
        const auto read = [&text](qint64 start, qint64 length) { return text.mid(start, length); };
        const int inner = int(details[1] - tree.nodes.data());
        QCOMPARE(MarkdownFormat().path(tree, inner, read), QStringLiteral("Doc › Outer › Inner"));

        // Not closed: a warning, and the block runs to the end.
        const StructureTree open = parse("<details>\n<summary>S</summary>\ntext\n");
        QCOMPARE(open.errors.size(), size_t(1));
        QCOMPARE(open.errors[0].severity, SyntaxError::Severity::Warning);
        QVERIFY(!open.nodes[0].closed);

        // The rendered view shows a triangle for <summary>.
        std::vector<InlineObject> objects;
        MarkdownFormat().inlineObjects("<summary>Title</summary>", objects);
        QCOMPARE(objects.size(), size_t(1));
        QCOMPARE(objects[0].kind, InlineObject::Kind::Text);
        QCOMPARE(objects[0].length, 9);
        QVERIFY(objects[0].text.startsWith(QChar(0x25B8)));
    }

    // HTML comments over several lines: a range of the tree, nothing inside is Markdown.
    void commentsOverSeveralLines()
    {
        const QByteArray text = "before <!-- start\n# not a heading\n\n```\nend --> after\n# Real\n";
        const StructureTree tree = parse(text);
        QCOMPARE(tree.ranges.size(), size_t(1));
        QCOMPARE(tree.ranges[0].kind, TokenKind::Comment);
        QCOMPARE(tree.ranges[0].start, qint64(text.indexOf("<!--")));
        QCOMPARE(tree.ranges[0].end, qint64(text.indexOf("-->") + 3));
        int sections = 0;
        for (const StructureNode &node : tree.nodes)
            sections += node.kind == StructureNode::Kind::Section;
        QCOMPARE(sections, 1); // only "# Real"; the fence inside the comment opens no code block
        QVERIFY(tree.errors.empty());

        // A comment that closes on its line, or one inside `code`, is nothing special.
        QVERIFY(parse("a <!-- b --> c\n# H\n").ranges.empty());
        QVERIFY(parse("`<!--` is how it starts\n# H\n").ranges.empty());

        // Never closed: a warning and a comment to the end.
        const QByteArray open = "text\n<!-- forgotten\n# gone\n";
        const StructureTree unclosed = parse(open);
        QCOMPARE(unclosed.errors.size(), size_t(1));
        QCOMPARE(unclosed.errors[0].offset, qint64(open.indexOf("<!--")));
        QCOMPARE(unclosed.ranges.back().end, qint64(open.size()));
    }

    // GitHub's whole emoji list (gemoji), not only the common ones.
    void allEmojiShortcodes()
    {
        QCOMPARE(markdownEmoji("smile"), QStringLiteral("\U0001F604"));
        QCOMPARE(markdownEmoji("+1"), QStringLiteral("\U0001F44D"));
        QCOMPARE(markdownEmoji("de"), QStringLiteral("\U0001F1E9\U0001F1EA")); // a flag: two code points
        QCOMPARE(markdownEmoji("axe"), QStringLiteral("\U0001FA93"));           // not in the old list
        QCOMPARE(markdownEmoji("hand_with_index_finger_and_thumb_crossed"), QStringLiteral("\U0001FAF0"));
        QVERIFY(markdownEmoji("octocat").isEmpty()); // GitHub's own image, no Unicode emoji
        QVERIFY(markdownEmoji("no_such_emoji").isEmpty());
        QVERIFY(markdownEmoji("").isEmpty());

        std::vector<InlineObject> objects;
        MarkdownFormat().inlineObjects(":hand_with_index_finger_and_thumb_crossed: and :axe:", objects);
        QCOMPARE(objects.size(), size_t(2));
        QCOMPARE(objects[1].text, QStringLiteral("\U0001FA93"));
    }

    // Boxes and tables of the rendered view: found by the analysis.
    void blocksAreFound()
    {
        const QByteArray text = "# T\n\n"
                                "| Name | Size |\n"
                                "|:-----|-----:|\n"
                                "| a    | 12345678 |\n"
                                "| bé   | 1 |\n"
                                "\n"
                                "> quoted\n"
                                "> twice\n"
                                "\n"
                                "```json\n"
                                "{\"a\": 1}\n"
                                "```\n"
                                "| not | a table |\n";
        const StructureTree tree = parse(text);
        QCOMPARE(tree.blocks.size(), size_t(3));
        const BlockDecoration &table = tree.blocks[0];
        QCOMPARE(table.kind, BlockDecoration::Kind::Table);
        QCOMPARE(table.start, qint64(text.indexOf("| Name")));
        QCOMPARE(table.end, qint64(text.indexOf("| 1 |") + 5));
        QCOMPARE(table.columns, (std::vector<int>{4, 8})); // "Name", "12345678" (characters, not bytes)
        QCOMPARE(table.alignments, (std::vector<quint8>{0, 2}));
        QVERIFY(table.border.isValid() && table.headerBackground.isValid());
        QCOMPARE(tree.blocks[1].kind, BlockDecoration::Kind::Quote);
        QCOMPARE(tree.blocks[1].end, qint64(text.indexOf("> twice") + 7));
        const BlockDecoration &code = tree.blocks[2];
        QCOMPARE(code.kind, BlockDecoration::Kind::Code);
        QCOMPARE(code.language, QStringLiteral("json"));
        QCOMPARE(code.start, qint64(text.indexOf("```json")));
        QVERIFY(code.background.isValid());

        // Switched off in the settings: no table.
        MarkdownFormat format;
        MarkdownFormat::BlockStyle style;
        style.tables = false;
        format.setBlockStyle(style);
        const std::atomic_bool cancelled = false;
        QCOMPARE(format.analyze(text, cancelled).blocks.size(), size_t(2));

        // A line of dashes alone under a row with pipes is taken as the separator too.
        const StructureTree loose = parse("| abc | def | ghi |\n-------------------\n| 1 | 2 | 3 |\n");
        QCOMPARE(loose.blocks.size(), size_t(1));
        QCOMPARE(loose.blocks[0].kind, BlockDecoration::Kind::Table);
        QCOMPARE(loose.blocks[0].columns.size(), size_t(3));
    }

    // Preferences > Plugins > Markdown: the page changes the plugin's block style.
    void settingsPageChangesTheStyle()
    {
        MarkdownPlugin plugin;
        std::unique_ptr<PluginSettingsPage> page(plugin.createSettingsPage(nullptr));
        QVERIFY(page);
        page->widget()->findChild<QCheckBox *>("markdownTables")->setChecked(false);
        page->widget()->findChild<QSpinBox *>("markdownPadding")->setValue(11);
        page->apply();
        QVERIFY(!plugin.format().blockStyle().tables);
        QCOMPARE(plugin.format().blockStyle().padding, 11);
        QVERIFY(plugin.format().blockStyle().codeBoxes);
    }

    // ---------------------------------------------------------------- highlighting

    void headingsAndInlineFormatting()
    {
        QCOMPARE(kinds("## Title *x*"), QStringLiteral("## =markup | Title =heading/b | *=markup | x=heading/bi | *=markup"));
        QCOMPARE(kinds("a **bold** b"), QStringLiteral("**=markup | bold=plain/b | **=markup"));
        QCOMPARE(kinds("*it* and _it_ and ***both***"),
                 QStringLiteral("*=markup | it=plain/i | *=markup | _=markup | it=plain/i | _=markup | ***=markup | "
                                "both=plain/bi | ***=markup"));
        QCOMPARE(kinds("~~gone~~"), QStringLiteral("~~=markup | gone=plain/s | ~~=markup"));
        QCOMPARE(kinds("use `a*b*c` here"), QStringLiteral("`=markup | a*b*c=code/c | `=markup"));
        QCOMPARE(kinds("snake_case_name and 2 * 3 * 4"), QString()); // _ not inside words, * not around spaces
        QCOMPARE(kinds("\\*not\\*"), QStringLiteral("\\=markup | \\=markup"));
    }

    void linksAndImages()
    {
        QCOMPARE(kinds("[the site](https://example.org)"),
                 QStringLiteral("[=markup | the site=link/u | ](https://example.org)=markup"));
        QCOMPARE(kinds("![logo](img/logo.png)"), QStringLiteral("![=markup | logo=link/i | ](img/logo.png)=markup"));
        QCOMPARE(kinds("see https://example.org/x."), QStringLiteral("https://example.org/x=link/u"));
        QCOMPARE(kinds("<mail@example.org>"), QStringLiteral("<=markup | mail@example.org=link/u | >=markup"));
    }

    void blocks()
    {
        QCOMPARE(kinds("- item"), QStringLiteral("-=punct"));
        QCOMPARE(kinds("  2) item"), QStringLiteral("2)=punct"));
        QCOMPARE(kinds("- [x] done"), QStringLiteral("- =punct | [x]=bool")); // the marker and its blank give way to the checkbox
        QCOMPARE(kinds("> quoted"), QStringLiteral(">=markup | quoted=quote/i"));
        QCOMPARE(kinds("```cpp"), QStringLiteral("```=markup | cpp=tag"));
        QCOMPARE(kinds("---"), QStringLiteral("---=markup"));
        QCOMPARE(kinds("| a | b |"), QStringLiteral("|=punct | |=punct | |=punct"));
        QCOMPARE(kinds("|---|:-:|"), QStringLiteral("|---|:-:|=markup"));
    }

    // ---------------------------------------------------------------- structure

    void headingsBecomeSections()
    {
        const QByteArray text = "# Book\nintro\n## Chapter 1\ntext\n### Part\nmore\n## Chapter 2\nend\n\n# Appendix\nx\n";
        const StructureTree tree = parse(text);
        QCOMPARE(tree.nodes.size(), size_t(5));
        const auto read = [&](qint64 offset, qint64 length) { return text.mid(offset, length); };
        const MarkdownFormat markdown;
        QCOMPARE(markdown.path(tree, 2, read), QStringLiteral("Book › Chapter 1 › Part"));
        QCOMPARE(markdown.path(tree, 3, read), QStringLiteral("Book › Chapter 2"));
        QCOMPARE(tree.nodes[0].childCount, 2);
        // Folding: a section reaches to its last line with content.
        QCOMPARE(DocumentStructure::computeFoldRegions(tree, text),
                 (std::vector<FoldRegion>{{0, 7}, {2, 5}, {4, 5}, {6, 7}, {9, 10}}));
    }

    void setextHeadingsAndCodeBlocks()
    {
        const QByteArray text = "Title\n=====\n\n```\n# not a heading\n**not bold**\n```\nSub\n---\n";
        const StructureTree tree = parse(text);
        QCOMPARE(tree.nodes.size(), size_t(2)); // "Title" (level 1) and "Sub" (level 2), not the line in the code
        QCOMPARE(tree.nodes[1].parent, 0);
        QCOMPARE(tree.ranges.size(), size_t(3)); // heading "Title", the code, heading "Sub"
        QCOMPARE(tree.ranges[1].kind, TokenKind::Code);
        QCOMPARE(text.mid(tree.ranges[1].start, tree.ranges[1].end - tree.ranges[1].start),
                 QByteArray("# not a heading\n**not bold**\n"));
        QVERIFY(tree.errors.empty());
        QCOMPARE(parse("```\ncode\n").errors.size(), size_t(1)); // not closed
    }

    // ---------------------------------------------------------------- lists

    void enterContinuesTheList()
    {
        Editor editor("- first");
        editor.press(Qt::Key_Return);
        QCOMPARE(editor.withCaret(), QByteArray("- first\n- |"));
        editor.type("second");
        editor.press(Qt::Key_Return);
        editor.press(Qt::Key_Return); // an empty item ends the list
        QCOMPARE(editor.withCaret(), QByteArray("- first\n- second\n|"));
    }

    void numbersTasksAndQuotes()
    {
        Editor ordered("1. one");
        ordered.press(Qt::Key_Return);
        QCOMPARE(ordered.withCaret(), QByteArray("1. one\n2. |"));
        Editor task("  - [x] done");
        task.press(Qt::Key_Return);
        QCOMPARE(task.withCaret(), QByteArray("  - [x] done\n  - [ ] |"));
        Editor quote("> said");
        quote.press(Qt::Key_Return);
        QCOMPARE(quote.withCaret(), QByteArray("> said\n> |"));
        Editor plain("text");
        plain.press(Qt::Key_Return);
        QCOMPARE(plain.withCaret(), QByteArray("text\n|"));
    }

    void controlEnterStaysInTheItem()
    {
        Editor editor("- an item");
        editor.press(Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(editor.withCaret(), QByteArray("- an item\n  |"));
        editor.type("more of it");
        editor.press(Qt::Key_Return); // the line is not an item: just a new line
        QCOMPARE(editor.withCaret(), QByteArray("- an item\n  more of it\n  |"));
        Editor numbered("10. long");
        numbered.press(Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(numbered.withCaret(), QByteArray("10. long\n    |"));
    }

    void backspaceRemovesTheMarker()
    {
        Editor editor("- first\n  - ");
        editor.press(Qt::Key_Backspace);
        QCOMPARE(editor.withCaret(), QByteArray("- first\n  |"));
    }

    void splittingAnItem()
    {
        Editor editor("- first second");
        editor.view->setSelection(8, 8); // before "second"
        editor.press(Qt::Key_Return);
        QCOMPARE(editor.withCaret(), QByteArray("- first \n- |second"));
    }

    // ---------------------------------------------------------------- links

    void linkSpans()
    {
        const MarkdownFormat markdown;
        const QByteArray line = "see [docs](sub/a.md \"title\") and https://x.org";
        const auto link = markdown.linkAt(line, line.indexOf("docs"));
        QVERIFY(link);
        QCOMPARE(link->target, QStringLiteral("sub/a.md"));
        QCOMPARE(line.mid(link->start, link->length), QByteArray("[docs](sub/a.md \"title\")"));
        QCOMPARE(markdown.linkAt(line, line.indexOf("x.org"))->target, QStringLiteral("https://x.org"));
        QVERIFY(!markdown.linkAt(line, 1));
        QVERIFY(!markdown.linkAt("`[not](a link)`", 3));
    }

    void ctrlClickOpensLinks()
    {
        QTemporaryDir dir;
        const QByteArray text = "# Start\n[other](notes/other.md) and [up](#start)\n";
        Document document;
        QVERIFY(document.load(test::writeFile(dir, "readme.md", text)));
        EditorView view(&document);
        MarkdownFormat markdown;
        view.setFormat(&markdown);
        QTRY_VERIFY(view.structure()->tree());
        QSignalSpy activated(&view, &EditorView::linkActivated);
        view.openLink(view.linkAtOffset(text.indexOf("other"))->target);
        QCOMPARE(activated.size(), 1);
        QCOMPARE(activated[0][0].toUrl(), QUrl::fromLocalFile(dir.filePath("notes/other.md")));
        view.setSelection(document.size(), document.size());
        view.openLink(view.linkAtOffset(text.indexOf("up"))->target); // an anchor: jumps to the heading
        QCOMPARE(view.caretPosition(), 0);
        QCOMPARE(activated.size(), 1);
    }

    void windowOpensLinkedFiles()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        test::writeFile(dir, "other.md", "# Other\n");
        window.openFiles({test::writeFile(dir, "readme.md", "# Readme\n## Part\n[other](other.md)\n")});
        auto *view = window.currentEditor();
        QTRY_VERIFY(view->structure()->tree());
        view->setSelection(20, 20); // in "Part"... the path shows the headings
        QCOMPARE(window.findChild<QToolButton *>("structurePath")->text(), QStringLiteral("Readme › Part"));
        view->openLink(QStringLiteral("other.md"));
        QCOMPARE(window.documentCount(), 2);
        QVERIFY(window.findChild<QTabWidget *>()->tabText(1).startsWith("other.md"));
    }

    // Writes a picture to $WPLUS_SCREENSHOT (for looking at it by hand).
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("WPLUS_SCREENSHOT is not set");
        Editor editor("# Markdown in w+\n\nSome **bold**, *italic*, ~~gone~~ and `code`.\n"
                      "A [link](https://example.org) and https://w.plus.\n\n## Lists\n\n- one\n- [x] done\n- [ ] open\n"
                      "1. first\n\n> a quote with *style*\n\n```cpp\nint main() { return 0; } // not Markdown\n```\n");
        editor.view->resize(620, 420);
        QTRY_VERIFY(editor.view->structure()->tree());
        QVERIFY(editor.view->grab().save(target));
    }
};

QTEST_MAIN(TestMarkdown)
#include "tst_markdown.moc"
