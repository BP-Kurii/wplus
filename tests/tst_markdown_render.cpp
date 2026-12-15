// Markdown, step 2: the rendered view. Headings are larger and without #,
// markup is hidden outside the caret line, images, checkboxes, bullets and rules are
// drawn in place of their markup.

#include "TestUtil.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "editor/ImageCache.h"
#include "plugins/MarkdownPlugin.h"

#include <QApplication>
#include <QImage>
#include <QWheelEvent>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

namespace {

struct Editor
{
    Document document;
    MarkdownFormat markdown;
    std::unique_ptr<EditorView> view;

    explicit Editor(const QByteArray &text, bool rendered = true)
    {
        document.insert(0, text);
        document.setLineEnding(Document::LineEnding::LF);
        view = std::make_unique<EditorView>(&document);
        EditorSettings settings;
        settings.autoFormat = rendered;
        settings.showMinimap = false;
        view->setSettings(settings);
        view->setFormat(&markdown);
        view->resize(600, 300);
        view->setSelection(document.size(), document.size()); // at the end
    }
    int height(qint64 line) const { return view->rowHeightOfLine(line); }
    QString shown(qint64 line) const { return view->displayedLineText(line); }
    QWidget *viewport() const { return view->viewport(); }
};

QString objects(const QByteArray &line)
{
    std::vector<InlineObject> list;
    MarkdownFormat().inlineObjects(line, list);
    static const char *names[] = {"image", "checkbox", "bullet", "rule", "contents", "text"};
    QStringList result;
    for (const InlineObject &object : list) {
        QString text = QString::fromUtf8(line.mid(object.start, object.length)) + QLatin1Char('=')
                       + QLatin1String(names[int(object.kind)]);
        if (object.kind == InlineObject::Kind::Image)
            text += QStringLiteral("(%1,%2x%3)").arg(object.source).arg(object.width).arg(object.height);
        if (object.kind == InlineObject::Kind::Checkbox)
            text += object.checked ? QStringLiteral("(x)") : QStringLiteral("( )");
        result << text;
    }
    return result.join(QStringLiteral(" | "));
}

void sendMouse(QWidget *widget, QEvent::Type type, QPointF point, Qt::MouseButtons buttons)
{
    QMouseEvent event(type, point, widget->mapToGlobal(point), Qt::LeftButton, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(widget, &event);
}

QString writeImage(const QTemporaryDir &dir, const QString &name, int width, int height)
{
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(Qt::darkCyan);
    const QString path = dir.filePath(name);
    image.save(path);
    return path;
}

} // namespace

class TestMarkdownRender : public QObject
{
    Q_OBJECT

private slots:
    // Tables: the cells sit in their columns, the pipes are hidden; with the caret in
    // the table it is text again.
    void tablesHaveColumns()
    {
        const QByteArray text = "| A | Long header |\n|---|---:|\n| xx | 1 |\n| y | 22 |\n\nafter\n";
        Editor editor(text);
        QTRY_VERIFY(editor.view->structure()->tree() && !editor.view->structure()->isPending()
                    && !editor.view->structure()->tree()->blocks.empty());
        editor.view->setSelection(text.size(), text.size()); // after the table
        const qreal xx = editor.view->characterX(text.indexOf("xx"));
        const qreal y = editor.view->characterX(text.indexOf("y |"));
        QCOMPARE(xx, y);                                                   // the same column
        QCOMPARE(editor.view->characterX(text.indexOf("A |")), xx);
        // Right-aligned numbers end at the same x.
        const qreal one = editor.view->characterX(text.indexOf("1 |") + 1);
        const qreal twentyTwo = editor.view->characterX(text.indexOf("22 |") + 2);
        QCOMPARE(one, twentyTwo);
        QVERIFY(!editor.shown(2).contains(QLatin1Char('|')));
        QVERIFY(editor.height(1) < editor.height(2)); // the |---| row is a thin line

        // The caret in the table: its markup comes back.
        editor.view->setSelection(text.indexOf("xx"), text.indexOf("xx"));
        QVERIFY(editor.shown(2).contains(QLatin1Char('|')));
        QCOMPARE(editor.height(1), editor.height(5));
    }

    void codeBlocksAreBoxes()
    {
        const QByteArray text = "intro\n\n```json\n{\"a\": 1}\n```\n\nafter\n";
        Editor editor(text);
        QTRY_VERIFY(editor.view->structure()->tree() && !editor.view->structure()->isPending()
                    && !editor.view->structure()->tree()->blocks.empty());
        editor.view->setSelection(0, 0); // outside the block
        QVERIFY(editor.height(2) < editor.height(0)); // the fence is the box's border
        QVERIFY(editor.view->characterX(text.indexOf("{")) > editor.view->characterX(0)); // inside the box
        editor.view->setSelection(text.indexOf("{"), text.indexOf("{"));
        QCOMPARE(editor.shown(2), QStringLiteral("```json")); // edited: the fence is shown
    }

    // Bug 2026-11-22: typing below a code block made the box vanish for a moment on every key
    // (the tree was being analysed again), so the text below jumped up and down. The box stays,
    // moved with the edits, until the new tree is there.
    void codeBoxStaysWhileTyping()
    {
        const QByteArray text = "```json\n{\"a\": 1}\n```\n\nafter\n";
        Editor editor(text);
        QTRY_VERIFY(editor.view->structure()->tree() && !editor.view->structure()->isPending()
                    && !editor.view->structure()->tree()->blocks.empty());
        editor.view->setSelection(text.size(), text.size()); // below the block
        const int fence = editor.height(0);
        const qreal inside = editor.view->characterX(text.indexOf("{"));
        for (const char *typed : {"x", "y", "\b", "z"}) {
            if (*typed == '\b')
                QTest::keyClick(editor.view.get(), Qt::Key_Backspace);
            else
                QTest::keyClicks(editor.view.get(), QString::fromLatin1(typed));
            QVERIFY(editor.view->structure()->isPending()); // analysed again, not there yet
            QCOMPARE(editor.height(0), fence);                                   // still the box's border
            QCOMPARE(editor.view->characterX(text.indexOf("{")), inside);        // still inside the box
        }
        // A new line above the block moves it along.
        editor.view->setSelection(0, 0);
        QTest::keyClicks(editor.view.get(), "intro");
        QTest::keyClick(editor.view.get(), Qt::Key_Return);
        QVERIFY(editor.view->structure()->isPending());
        editor.view->setSelection(editor.view->document()->size(), editor.view->document()->size());
        QCOMPARE(editor.height(1), fence);
        QCOMPARE(editor.view->characterX(text.indexOf("{") + 6), inside);
        QTRY_VERIFY(!editor.view->structure()->isPending());
        QCOMPARE(editor.height(1), fence);
        QCOMPARE(editor.view->characterX(text.indexOf("{") + 6), inside);
    }

    // On a dark theme the light boxes of Markdown (made for a light page) turn dark, so the
    // theme's light text stays readable on them (user report 2026-12-15).
    void boxesAreDarkOnADarkTheme()
    {
        const QByteArray text = "| a | b |\n|---|---|\n| 1 | 2 |\n\n```\ncode\n```\n\n> quote\n\n> [!NOTE]\n> alert\n\nend";
        Editor editor(text);
        editor.view->setTheme(EditorTheme::dark());
        editor.view->setSelection(text.size(), text.size());
        QTRY_VERIFY(editor.view->structure()->tree() && !editor.view->structure()->isPending()
                    && editor.view->structure()->tree()->blocks.size() >= 4);
        const QImage image = editor.viewport()->grab().toImage();
        const auto middleOf = [&](qint64 line) {
            int y = 0;
            for (qint64 l = 0; l < line; ++l)
                y += editor.height(l);
            return y + editor.height(line) / 2;
        };
        const int boxX = editor.viewport()->width() - 20;
        const int tableX = editor.view->gutterWidth() + 12; // inside the first column
        const QColor text_ = EditorTheme::dark().text;
        for (const auto &[x, line] : {std::pair{tableX, qint64(0)}, std::pair{boxX, qint64(5)}, std::pair{boxX, qint64(8)},
                                      std::pair{boxX, qint64(11)}}) {
            const QColor box = image.pixelColor(x, line == 0 ? middleOf(0) - editor.height(0) / 2 + 3 : middleOf(line)); // the table: above the letters
            QVERIFY2(box.lightness() < 100, qPrintable(QStringLiteral("line %1: %2").arg(line).arg(box.name())));
            QVERIFY(text_.lightness() - box.lightness() > 100); // contrast to the text
        }
        // a light theme keeps the colors as they are
        editor.view->setTheme(EditorTheme());
        const QImage light = editor.viewport()->grab().toImage();
        QVERIFY(light.pixelColor(boxX, middleOf(5)).lightness() > 200);
    }

    void codeBoxKeepsItsBackgroundWhileTyping()
    {
        const QByteArray text = "# Head\n```json\n{\"a\": 1}\n```\n\n> quote\n\nafter\n";
        for (const qint64 caret : {qint64(text.size()), qint64(text.indexOf("1")), qint64(text.indexOf("quote") + 5)}) {
            Editor editor(text);
            QTRY_VERIFY(editor.view->structure()->tree() && !editor.view->structure()->isPending()
                        && !editor.view->structure()->tree()->blocks.empty());
            editor.view->setSelection(caret, caret);
            const auto colors = [&] {
                const QImage image = editor.viewport()->grab().toImage();
                const int x = editor.viewport()->width() - 20;
                const int code = editor.height(0) + editor.height(1) + editor.height(2) / 2;
                int quote = 0;
                for (qint64 line = 0; line < 5; ++line)
                    quote += editor.height(line);
                quote += editor.height(5) / 2;
                return std::pair{image.pixelColor(x, code), image.pixelColor(x, quote)};
            };
            // The boxes show their own colors, also on the tinted section around the caret.
            const auto before = colors();
            for (const QColor &box : {before.first, before.second})
                QVERIFY(box != EditorTheme().blockBackground && box != EditorTheme().background);
            // Keys at different paces: some land while the text is analysed, some after.
            for (int i = 0; i < 12; ++i) {
                QTest::keyClicks(editor.view.get(), "x");
                for (int check = 0; check < 2; ++check) {
                    const auto typing = colors();
                    QCOMPARE(typing.first, before.first);
                    QCOMPARE(typing.second, before.second);
                    QTest::qWait((i * 37) % 200);
                }
            }
        }
    }

    void objectsOfTheFormat()
    {
        QCOMPARE(objects("- item"), QStringLiteral("-=bullet"));
        QCOMPARE(objects("1. item"), QString());
        QCOMPARE(objects("- [ ] open"), QStringLiteral("[ ]=checkbox( )"));
        QCOMPARE(objects("  * [X] done"), QStringLiteral("[X]=checkbox(x)"));
        QCOMPARE(objects("---"), QStringLiteral("---=rule"));
        QCOMPARE(objects("==="), QStringLiteral("====rule")); // under a setext heading
        QCOMPARE(objects("![logo](img/a.png) text"), QStringLiteral("![logo](img/a.png)=image(img/a.png,0x0)"));
        QCOMPARE(objects("![a](b.png){width=300 height=20}"), QStringLiteral("![a](b.png){width=300 height=20}=image(b.png,300x20)"));
        QCOMPARE(objects("x <img src=\"c.png\" width=\"40px\" alt=\"C\"> y"),
                 QStringLiteral("<img src=\"c.png\" width=\"40px\" alt=\"C\">=image(c.png,40x0)"));
        QCOMPARE(objects("`![no](image.png)`"), QString()); // code
        QCOMPARE(objects("```"), QString());
    }

    void resizedImageMarkup()
    {
        const MarkdownFormat format;
        QCOMPARE(*format.resizedImage("![a](b.png)", 200), QByteArray("![a](b.png){width=200}"));
        QCOMPARE(*format.resizedImage("![a](b.png){width=10 height=5}", 200), QByteArray("![a](b.png){width=200}"));
        QCOMPARE(*format.resizedImage("<img src=\"b.png\" width=\"10\" height=\"5\">", 200),
                 QByteArray("<img src=\"b.png\" width=\"200\">"));
        QCOMPARE(*format.resizedImage("<img src=\"b.png\"/>", 200), QByteArray("<img src=\"b.png\" width=\"200\"/>"));
        QVERIFY(!format.resizedImage("[link](b.png)", 200));
    }

    void headingsAreLargerAndWithoutHashes()
    {
        Editor editor("# Big\ntext\n## Middle\n#### Small\n###### Tiny\n");
        QCOMPARE(editor.shown(0), QStringLiteral("Big"));
        QCOMPARE(editor.shown(2), QStringLiteral("Middle"));
        QVERIFY(editor.height(0) > editor.height(2));
        QVERIFY(editor.height(2) > editor.height(3));
        QVERIFY(editor.height(3) > editor.height(1));
        QVERIFY(editor.height(4) >= editor.height(1)); // never smaller than a line
        QCOMPARE(editor.height(1), editor.height(5));
    }

    void setextHeadings()
    {
        Editor editor("Title\n=====\n\ntext\n");
        QTRY_VERIFY(editor.view->structure()->tree());
        QVERIFY(editor.height(0) > editor.height(3));
        QCOMPARE(editor.shown(1), QStringLiteral("―")); // the underline is drawn as a line
    }

    void markupShowsOnlyOnTheCaretLine()
    {
        Editor editor("Some **bold**, *italic*, `code` and [a link](https://w.plus).\nnext");
        QCOMPARE(editor.shown(0), QStringLiteral("Some bold, italic, code and a link."));
        editor.view->setSelection(2, 2);
        QCOMPARE(editor.shown(0), QStringLiteral("Some **bold**, *italic*, `code` and [a link](https://w.plus)."));
        editor.view->setSelection(editor.document.size(), 3); // a selection reveals the lines it touches
        QCOMPARE(editor.shown(0), QStringLiteral("Some **bold**, *italic*, `code` and [a link](https://w.plus)."));
    }

    // Emphasis and code that open on one line of a paragraph and close on the next (text
    // wrapped by hand) are rendered too: the tree carries them as ranges.
    void emphasisOverSeveralLines()
    {
        const QByteArray text = "Some **bold\ntext** and *it\nalic*, `co\nde`, ~~gone\nnow~~.\n"
                                "- item **one\n  two** end\n"
                                "\n"
                                "a snake_case\nname_here and **lone\n\nnext** para\n";
        Editor editor(text);
        QTRY_VERIFY(editor.view->structure()->tree() && !editor.view->structure()->isPending());
        const auto at = [&](const char *word) { return qint64(text.indexOf(word)); };
        QVERIFY(editor.view->displayedStyleAt(at("bold")) & StyleBold);
        QVERIFY(editor.view->displayedStyleAt(at("text**")) & StyleBold);
        QVERIFY(!(editor.view->displayedStyleAt(at("Some")) & StyleBold));
        QVERIFY(!(editor.view->displayedStyleAt(at(" and")) & StyleBold));
        QVERIFY(editor.view->displayedStyleAt(at("alic")) & StyleItalic);
        QVERIFY(editor.view->displayedStyleAt(at("de`")) & StyleCode);
        QVERIFY(editor.view->displayedStyleAt(at("now~~")) & StyleStrikethrough);
        QVERIFY(editor.view->displayedStyleAt(at("two**")) & StyleBold);
        // The markup is hidden outside the caret's line.
        QCOMPARE(editor.shown(0), QStringLiteral("Some bold"));
        QCOMPARE(editor.shown(1), QStringLiteral("text and it"));
        QCOMPARE(editor.shown(2), QStringLiteral("alic, co"));
        QCOMPARE(editor.shown(3), QStringLiteral("de, gone"));
        QCOMPARE(editor.shown(4), QStringLiteral("now."));
        // Not across a blank line, not inside words.
        QVERIFY(!(editor.view->displayedStyleAt(at("case")) & StyleItalic));
        QVERIFY(!(editor.view->displayedStyleAt(at("lone")) & StyleBold));
        QVERIFY(!(editor.view->displayedStyleAt(at("next")) & StyleBold));
    }

    void rawViewShowsEverything()
    {
        Editor editor("# Big\n- [ ] task\ntext\n", false);
        QCOMPARE(editor.shown(0), QStringLiteral("# Big"));
        QCOMPARE(editor.shown(1), QStringLiteral("- [ ] task"));
        QCOMPARE(editor.height(0), editor.height(2));
    }

    void codeBlocksAreNotRendered()
    {
        Editor editor("```\n# not a heading\n- [ ] no box **x**\n```\n");
        QTRY_VERIFY(editor.view->structure()->tree());
        QCOMPARE(editor.shown(1), QStringLiteral("# not a heading"));
        QCOMPARE(editor.shown(2), QStringLiteral("- [ ] no box **x**"));
        QCOMPARE(editor.height(1), editor.height(4));
    }

    void bulletsAndRules()
    {
        Editor editor("- item\n  * inner\n1. first\n\n---\n\nend");
        QCOMPARE(editor.shown(0), QStringLiteral("• item"));
        QCOMPARE(editor.shown(1), QStringLiteral("  • inner"));
        QCOMPARE(editor.shown(2), QStringLiteral("1. first"));
        QCOMPARE(editor.shown(4), QStringLiteral("―"));
    }

    // [[TOC]]: a list of the headings up to level 4; a click jumps to one; with the
    // caret on its line the markup shows; new headings appear.
    void tableOfContents()
    {
        QCOMPARE(objects("[[TOC]]"), QStringLiteral("[[TOC]]=contents"));
        QCOMPARE(objects("  [[_toc_]] "), QStringLiteral("[[_toc_]]=contents"));
        QCOMPARE(objects("[TOC]"), QStringLiteral("[TOC]=contents"));
        QCOMPARE(objects("see [[TOC]]"), QString());

        const QByteArray text = "[[TOC]]\n\n# One\n\n## Two\n\n### Three\n\n#### Four\n\n##### Five\n\n# Six\n\nend";
        Editor editor(text);
        QTRY_VERIFY(editor.view->structure()->tree() && !editor.view->structure()->isPending());
        QTRY_COMPARE(editor.shown(0), QStringLiteral("[contents]"));
        const int rows = 5; // One, Two, Three, Four, Six (not level 5)
        const int lineHeight = editor.height(16);
        QCOMPARE(editor.height(0), rows * lineHeight + 18);

        // A click on the second entry goes to "## Two".
        const QPoint two(editor.view->gutterWidth() + 4 + 30, 3 + 6 + lineHeight + lineHeight / 2);
        QTest::mouseClick(editor.viewport(), Qt::LeftButton, {}, two);
        QCOMPARE(editor.view->caretPosition(), qint64(text.indexOf("## Two")));

        // A new heading: the list grows.
        editor.document.insert(editor.document.size(), "\n\n## Seven");
        QTRY_COMPARE(editor.height(0), (rows + 1) * lineHeight + 18);

        // The caret on its line: the markup.
        editor.view->setSelection(2, 2);
        QCOMPARE(editor.shown(0), QStringLiteral("[[TOC]]"));
    }

    // Emoji shortcodes and footnote jumps.
    void emojiAndFootnotes()
    {
        QCOMPARE(objects("I :heart: it"), QStringLiteral(":heart:=text"));
        QCOMPARE(objects("12:30:45 and :nope: and `:smile:`"), QString());
        const QByteArray text = "I :+1: it[^1]\n\n[^1]: The note.\n\nend";
        Editor editor(text);
        QCOMPARE(editor.shown(0), QStringLiteral("I \U0001F44D it[1]"));
        QTRY_VERIFY(editor.view->structure()->tree() && !editor.view->structure()->isPending());
        editor.view->openLink(QStringLiteral("#^1"));
        QCOMPARE(editor.view->caretPosition(), qint64(text.indexOf("[^1]:")));
    }

    void clickTogglesACheckbox()
    {
        Editor editor("- [ ] open\n- [x] done\n\nend");
        QCOMPARE(editor.shown(0), QStringLiteral("☐ open"));
        QCOMPARE(editor.shown(1), QStringLiteral("☑ done"));
        const qint64 caret = editor.view->caretPosition();
        // The checkbox is the first thing in the line (the "- " before it is hidden).
        const QPoint box(editor.view->gutterWidth() + 4 + 6, editor.height(0) / 2);
        QTest::mouseClick(editor.viewport(), Qt::LeftButton, {}, box);
        QCOMPARE(editor.document.read(0, 10), QByteArray("- [x] open"));
        QCOMPARE(editor.view->caretPosition(), caret); // the caret stays where it was
        QTest::mouseClick(editor.viewport(), Qt::LeftButton, {}, box + QPoint(0, editor.height(0)));
        QCOMPARE(editor.document.read(11, 10), QByteArray("- [ ] done"));
        editor.view->undo();
        QCOMPARE(editor.document.read(11, 10), QByteArray("- [x] done"));
        editor.view->undo();
        QCOMPARE(editor.document.read(0, 10), QByteArray("- [ ] open"));
    }

    void listItemsWrapBelowTheirText()
    {
        Editor editor("- " + QByteArray("word ").repeated(60) + "\n1. " + QByteArray("more ").repeated(60) + "\nend");
        EditorSettings settings = editor.view->settings();
        settings.wrapMode = WrapMode::WindowWidth;
        editor.view->setSettings(settings);
        QVERIFY(editor.view->rowCountOfLine(0) > 2);
        const qreal text = editor.view->rowIndentOfLine(0, 1);
        QVERIFY2(text > 0, qPrintable(QString::number(text))); // not at the bullet
        QCOMPARE(editor.view->rowIndentOfLine(0, 2), text);
        QVERIFY(editor.view->rowIndentOfLine(1, 1) > 0); // numbered items too
        // Without a list the rows start at the left.
        Editor plain(QByteArray("word ").repeated(60) + "\nend");
        plain.view->setSettings(settings);
        QCOMPARE(plain.view->rowIndentOfLine(0, 1), 0);
    }

    void listItemsHaveMoreSpace()
    {
        Editor editor("- one\n- two\nplain\n1. three\n");
        QVERIFY(editor.height(0) > editor.height(2));
        QCOMPARE(editor.height(3), editor.height(0));
        Editor raw("- one\nplain\n", false);
        QCOMPARE(raw.height(0), raw.height(1));
    }

    void moreRoomBetweenBulletAndText()
    {
        Editor editor("- item\n  item\nend");
        const auto caretX = [&](qint64 offset) {
            editor.view->setSelection(offset, offset);
            return static_cast<QWidget *>(editor.view.get())->inputMethodQuery(Qt::ImCursorRectangle).toRect().x();
        };
        QVERIFY(caretX(2) > caretX(9)); // before "item": the bullet's line has a wider gap
    }

    void markerStaysWhileEditingTheText()
    {
        Editor editor("- [ ] task\n- item\nend");
        editor.view->setSelection(8, 8); // in "task"
        QCOMPARE(editor.shown(0), QStringLiteral("☐ task"));
        editor.view->setSelection(6, 6); // at the start of the text
        QCOMPARE(editor.shown(0), QStringLiteral("☐ task"));
        editor.view->setSelection(3, 3); // inside the marker: it shows as text
        QCOMPARE(editor.shown(0), QStringLiteral("- [ ] task"));
        editor.view->setSelection(15, 15); // in "item"
        QCOMPARE(editor.shown(1), QStringLiteral("• item"));
        editor.view->setSelection(11, 15); // a selection that starts in the marker
        QCOMPARE(editor.shown(1), QStringLiteral("- item"));
        // Inline markup in the caret's line still shows, so it can be edited.
        Editor bold("- some **bold** text\nend");
        bold.view->setSelection(4, 4);
        QCOMPARE(bold.shown(0), QStringLiteral("• some **bold** text"));
    }

    void checkboxInTheCaretLineToggles()
    {
        Editor editor("- [ ] task\nend");
        editor.view->setSelection(8, 8); // the caret in the same line
        const QPoint box(editor.view->gutterWidth() + 4 + 6, editor.height(0) / 2);
        QTest::mouseClick(editor.viewport(), Qt::LeftButton, {}, box);
        QCOMPARE(editor.document.read(0, 10), QByteArray("- [x] task"));
        QCOMPARE(editor.view->caretPosition(), 8);
    }

    void imagesTakeTheirSize()
    {
        QTemporaryDir dir;
        const QString wide = writeImage(dir, "wide.png", 120, 60);
        writeImage(dir, "small.png", 80, 40);
        const QByteArray text = "![wide](" + wide.toUtf8() + ")\n"
                                "![small](" + dir.filePath("small.png").toUtf8() + "){width=40}\n"
                                "<img src=\"" + wide.toUtf8() + "\" height=\"30\">\n"
                                "![web](https://example.org/a.png)\n"
                                "![missing](nothing.png)\n"
                                "end";
        Editor editor(text);
        QCOMPARE(editor.shown(0), QStringLiteral("[image]"));
        QTRY_COMPARE(editor.height(0), 60 + 6); // loads in the background
        QTRY_COMPARE(editor.height(1), std::max(20 + 6, editor.height(5)));
        QTRY_COMPARE(editor.height(2), 30 + 6);
        QCOMPARE(editor.shown(3), QStringLiteral("[image]"));
        QVERIFY(editor.height(3) > editor.height(5)); // a box with the alternative text
        QVERIFY(editor.height(4) > editor.height(5));
        editor.view->setSelection(1, 1); // in the line: its markup shows instead
        QCOMPARE(editor.shown(0), QString::fromUtf8(text.left(text.indexOf('\n'))));
        QCOMPARE(editor.height(0), editor.height(5));
    }

    // An SVG in a Markdown file must not make w+ read the files it refers to (\\server\x.png
    // sends the Windows sign-in there): Qt's SVG reader would load them by itself.
    void svgReferencesAreNotFollowed()
    {
        QCOMPARE(ImageCache::withoutExternalReferences(
                     "<image href='file:///etc/x.png'/><image xlink:href=\"\\\\server\\x.png\"/><use href='#a'/>"
                     "<image href='data:image/png;base64,AA'/><image href='data:image/svg+xml;base64,AA'/>"),
                 QByteArray("<image href=''/><image xlink:href=\"\"/><use href='#a'/>"
                            "<image href='data:image/png;base64,AA'/><image href=''/>"));
        QTemporaryDir dir;
        const QString red = writeImage(dir, "red.png", 20, 20);
        QImage fill(20, 20, QImage::Format_RGB32);
        fill.fill(Qt::red);
        fill.save(red);
        const QString svg = test::writeFile(dir, "pic.svg",
                                            "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' "
                                            "width='20' height='20'><image width='20' height='20' xlink:href='" + red.toUtf8() + "'/></svg>");
        const ImageCache::Entry *entry = &ImageCache::instance().lookup(svg);
        QTRY_VERIFY((entry = &ImageCache::instance().lookup(svg))->state != ImageCache::State::Loading);
        QCOMPARE(entry->state, ImageCache::State::Ready);
        QVERIFY(qRed(entry->image.pixel(10, 10)) < 128); // the referenced red picture is not drawn
    }

    void imagesResizeWithTheMouse()
    {
        QTemporaryDir dir;
        const QString path = writeImage(dir, "pic.png", 120, 60);
        Editor editor("![pic](" + path.toUtf8() + ")\nend");
        QTRY_COMPARE(editor.height(0), 60 + 6);
        const int left = editor.view->gutterWidth() + 4 + 2; // the image's left edge
        const QPoint inside(left + 50, 30);
        QTest::mouseClick(editor.viewport(), Qt::LeftButton, {}, inside); // selects the image
        QCOMPARE(editor.view->caretPosition(), editor.document.size()); // the caret does not move
        const QPointF handle(left + 120 - 1, 3 + 60 - 1);
        sendMouse(editor.viewport(), QEvent::MouseButtonPress, handle, Qt::LeftButton);
        sendMouse(editor.viewport(), QEvent::MouseMove, handle + QPointF(60, 0), Qt::LeftButton);
        sendMouse(editor.viewport(), QEvent::MouseButtonRelease, handle + QPointF(60, 0), Qt::NoButton);
        QCOMPARE(editor.document.read(0, editor.document.size()), "![pic](" + path.toUtf8() + "){width=180}\nend");
        QCOMPARE(editor.height(0), 90 + 6);
        editor.view->undo();
        QCOMPARE(editor.document.read(0, editor.document.size()), "![pic](" + path.toUtf8() + ")\nend");
    }

    void caretStaysVisibleWithTallRows()
    {
        QByteArray text;
        for (int i = 0; i < 30; ++i)
            text += "# Heading " + QByteArray::number(i) + "\nsome text\n";
        Editor editor(text);
        editor.view->setFocus();
        QTest::keyClick(editor.view.get(), Qt::Key_End, Qt::ControlModifier);
        const QRect caret = static_cast<QWidget *>(editor.view.get())->inputMethodQuery(Qt::ImCursorRectangle).toRect();
        QVERIFY2(caret.bottom() <= editor.viewport()->height() && caret.top() >= 0,
                 qPrintable(QStringLiteral("caret at %1").arg(caret.top())));
        QTest::keyClick(editor.view.get(), Qt::Key_Home, Qt::ControlModifier);
        QCOMPARE(editor.view->topOffset(), 0);
        for (int i = 0; i < 40; ++i) // down through headings of different heights
            QTest::keyClick(editor.view.get(), Qt::Key_Down);
        const QRect after = static_cast<QWidget *>(editor.view.get())->inputMethodQuery(Qt::ImCursorRectangle).toRect();
        QVERIFY(after.bottom() <= editor.viewport()->height() && after.top() >= 0);
    }

    // The mouse wheel passes a tall image in steps of one line height instead of jumping
    // over its whole height (user report 2026-12-15), and back the same way.
    void wheelScrollsThroughATallImage()
    {
        QTemporaryDir dir;
        const QString path = writeImage(dir, "tall.png", 100, 600);
        Editor editor("one\ntwo\n![tall](" + path.toUtf8() + ")\nafter\nmore\nend");
        QTRY_COMPARE(editor.height(2), 600 + 6);
        const qint64 imageLine = editor.document.lineStart(2);
        const int step = editor.view->lineHeight();
        const auto wheel = [&](int notches) {
            QWheelEvent event(QPointF(100, 100), editor.viewport()->mapToGlobal(QPointF(100, 100)), {}, QPoint(0, 120 * notches),
                              Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(editor.viewport(), &event);
        };
        QList<int> stops; // the pixels of the image scrolled out after each notch
        for (int i = 0; i < 100 && editor.view->topOffset() <= imageLine; ++i) {
            wheel(-1);
            if (editor.view->topOffset() == imageLine)
                stops << editor.view->topPixelOffset();
        }
        QVERIFY2(stops.size() > 10, qPrintable(QString::number(stops.size())));
        for (int i = 1; i < stops.size(); ++i)
            QVERIFY2(stops[i] - stops[i - 1] <= 3 * step && stops[i] > stops[i - 1], qPrintable(QString::number(stops[i])));
        QVERIFY(stops.last() > 600 - 4 * step); // nearly through when the next line comes to the top
        QVERIFY(editor.document.lineOfOffset(editor.view->topOffset()) >= 3); // past the image (3 lines per notch)
        // back up: the same stops in reverse
        QList<int> back;
        for (int i = 0; i < 100 && editor.view->topOffset() >= imageLine && !(editor.view->topOffset() == imageLine
                                                                              && editor.view->topPixelOffset() == 0); ++i) {
            wheel(1);
            if (editor.view->topOffset() == imageLine)
                back.prepend(editor.view->topPixelOffset());
        }
        for (int i = 1; i < back.size(); ++i)
            QVERIFY(back[i] > back[i - 1] && back[i] - back[i - 1] <= 3 * step);
        QCOMPARE(editor.view->topPixelOffset(), 0);
        QVERIFY(back.size() > 10);
        // clicks below the scrolled image still hit the right line
        while (editor.view->topOffset() < imageLine || editor.view->topPixelOffset() < 450)
            wheel(-1);
        const int visible = editor.height(2) - editor.view->topPixelOffset(); // of the image
        QTest::mouseClick(editor.viewport(), Qt::LeftButton, {}, QPoint(editor.view->gutterWidth() + 6, visible + 3));
        QCOMPARE(editor.document.lineOfOffset(editor.view->caretPosition()), 3);
        QCOMPARE(editor.view->topOffset(), imageLine); // the click does not move the view
    }

    void clicksHitTheRightLine()
    {
        Editor editor("# Big heading\nsecond\nthird");
        const int first = editor.height(0);
        QTest::mouseClick(editor.viewport(), Qt::LeftButton, {}, QPoint(editor.view->gutterWidth() + 6, first + 3));
        QCOMPARE(editor.document.lineOfOffset(editor.view->caretPosition()), 1);
        QTest::mouseClick(editor.viewport(), Qt::LeftButton, {}, QPoint(editor.view->gutterWidth() + 6, first - 3));
        QCOMPARE(editor.document.lineOfOffset(editor.view->caretPosition()), 0);
    }

    // Writes a picture to $WPLUS_SCREENSHOT (for looking at it by hand).
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("WPLUS_SCREENSHOT is not set");
        QTemporaryDir dir;
        const QString path = writeImage(dir, "pic.png", 160, 48);
        Editor editor("# Markdown in w+\n\nSome **bold**, *italic*, ~~gone~~ and `code`.\n"
                      "A [link](https://example.org) and https://w.plus.\n\n## Lists\n\n- one\n  - nested\n"
                      "- a long item that wraps onto a second row, which starts below the text of the item\n"
                      "- [x] done\n- [ ] open\n1. first\n\n---\n\n![pic](" + path.toUtf8() + "){width=120}\n"
                      "### Small heading\n\n> a quote with *style*\n");
        editor.view->resize(620, 600);
        EditorSettings settings = editor.view->settings();
        settings.wrapMode = WrapMode::WindowWidth;
        editor.view->setSettings(settings);
        editor.view->setSelection(0, 0);
        QTRY_VERIFY(editor.view->structure()->tree());
        QTest::qWait(300);
        QVERIFY(editor.view->grab().save(target));
    }
};

QTEST_MAIN(TestMarkdownRender)
#include "tst_markdown_render.moc"
