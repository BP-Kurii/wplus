#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/HtmlPage.h"
#include "core/NetworkPath.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/EditorView.h"
#include "editor/FormatRegistry.h"
#include "plugins/MarkdownHtml.h"

#include <QFile>
#include <QSettings>
#include <QtTest>

using namespace wplus;

namespace {

QString html(const QByteArray &markdown, const HtmlExportRequest &request = {})
{
    return markdownToHtml(markdown, request).body;
}

} // namespace

class TestHtmlExport : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void headings()
    {
        const HtmlExport out = markdownToHtml("# Hello *World*\n\n## Setup & Use ##\n\nIntro\n=====\n\nSub\n---\n\n## Setup & Use\n", {});
        QVERIFY2(out.body.contains("<h1 id=\"hello-world\">Hello <em>World</em></h1>"), qPrintable(out.body));
        QVERIFY(out.body.contains("<h2 id=\"setup--use\">Setup &amp; Use</h2>"));
        QVERIFY(out.body.contains("<h1 id=\"intro\">Intro</h1>"));
        QVERIFY(out.body.contains("<h2 id=\"sub\">Sub</h2>"));
        QVERIFY(out.body.contains("<h2 id=\"setup--use-1\">")); // repeated: -1
        QCOMPARE(out.title, QStringLiteral("Hello World"));
    }

    void inlines()
    {
        QCOMPARE(html("*a* **b** ***c*** _d_ ~~e~~"),
                 QStringLiteral("<p><em>a</em> <strong>b</strong> <em><strong>c</strong></em> <em>d</em> <del>e</del></p>\n"));
        QCOMPARE(html("snake_case_name and 2 * 3 * 4"), QStringLiteral("<p>snake_case_name and 2 * 3 * 4</p>\n"));
        QCOMPARE(html("use `a<b>` and ``x ` y``"), QStringLiteral("<p>use <code>a&lt;b&gt;</code> and <code>x ` y</code></p>\n"));
        QCOMPARE(html("a < b & c &amp; <kbd>Ctrl</kbd>"), QStringLiteral("<p>a &lt; b &amp; c &amp; <kbd>Ctrl</kbd></p>\n"));
        QCOMPARE(html("\\*not em\\* line  \nnext\\\nlast"), QStringLiteral("<p>*not em* line<br>\nnext<br>\nlast</p>\n"));
        QCOMPARE(html(":smile: and :nope:"), QStringLiteral("<p>\U0001F604 and :nope:</p>\n"));
    }

    void links()
    {
        QCOMPARE(html("[w+](https://example.com/a?b=1&c=2 \"Title\")"),
                 QStringLiteral("<p><a href=\"https://example.com/a?b=1&amp;c=2\" title=\"Title\">w+</a></p>\n"));
        QCOMPARE(html("See [docs][d] and [d].\n\n[d]: https://docs.example \"Docs\"\n"),
                 QStringLiteral("<p>See <a href=\"https://docs.example\" title=\"Docs\">docs</a> and "
                                "<a href=\"https://docs.example\" title=\"Docs\">d</a>.</p>\n"));
        QCOMPARE(html("<https://x.org> and https://y.org/p. and www.z.org"),
                 QStringLiteral("<p><a href=\"https://x.org\">https://x.org</a> and <a href=\"https://y.org/p\">https://y.org/p</a>. and "
                                "<a href=\"http://www.z.org\">www.z.org</a></p>\n"));
        QCOMPARE(html("![a *b*](img/logo.png \"Logo\")"), QStringLiteral("<p><img src=\"img/logo.png\" alt=\"a b\" title=\"Logo\"></p>\n"));
        HtmlExportRequest embed;
        embed.imageSource = [](const QString &source) { return QStringLiteral("data:x;") + source; };
        QCOMPARE(html("![x](p.png)", embed), QStringLiteral("<p><img src=\"data:x;p.png\" alt=\"x\"></p>\n"));
        QCOMPARE(html("[not a link] and [also](not a url)"), QStringLiteral("<p>[not a link] and [also](not a url)</p>\n"));
    }

    // A file from elsewhere must not put code into the page: no javascript:/vbscript:/data:
    // links, GFM's disallowed tags as text.
    void linksThatRunCode()
    {
        QCOMPARE(html("[a](javascript:alert(1)) [b](JaVaScript:x) <vbscript:x> ![c](data:text/html,x) ![d](data:image/png;base64,AA)"),
                 QStringLiteral("<p><a href=\"#\">a</a> <a href=\"#\">b</a> <a href=\"#\">vbscript:x</a> <img src=\"#\" alt=\"c\"> "
                                "<img src=\"data:image/png;base64,AA\" alt=\"d\"></p>\n"));
        QCOMPARE(html("x <script>alert(1)</script> <b>y</b>"), QStringLiteral("<p>x &lt;script>alert(1)&lt;/script> <b>y</b></p>\n"));
        QCOMPARE(html("<script>\nalert(1)\n</script>\n"), QStringLiteral("&lt;script>\nalert(1)\n&lt;/script>\n"));
        QVERIFY(html("a <iframe src=\"x\"> b").contains("&lt;iframe src=\"x\">"));
        QCOMPARE(html("[f](#fn-1) [h](#setup)"), QStringLiteral("<p><a href=\"#fn-1\">f</a> <a href=\"#setup\">h</a></p>\n"));
    }

    // Paths on other computers: w+ reads them by itself only for a document on the same one.
    void networkPaths()
    {
        QCOMPARE(networkHost("\\\\Server\\share\\a.png"), QStringLiteral("server"));
        QCOMPARE(networkHost("\\\\?\\UNC\\server\\share\\a.png"), QStringLiteral("server"));
        QCOMPARE(networkHost("file://server/share/a.png"), QStringLiteral("server"));
        QCOMPARE(networkHost("file:///home/a.png"), QString());
        QCOMPARE(networkHost("\\\\?\\C:\\a.png"), QString());
        QCOMPARE(networkHost("\\\\localhost\\c$\\a.png"), QString());
        QCOMPARE(networkHost("/home/user/a.png"), QString());
        QCOMPARE(networkHost("C:/Users/a.png"), QString());
        QCOMPARE(networkHost("img/a.png"), QString());
#ifdef Q_OS_WIN
        QCOMPARE(networkHost("//server/share/a.png"), QStringLiteral("server")); // Qt's own spelling of \\server
#endif
        QVERIFY(mayReadBySelf("/home/user/a.png", "/home/user/notes.md"));
        QVERIFY(!mayReadBySelf("\\\\attacker\\x\\a.png", "/home/user/notes.md"));
        QVERIFY(!mayReadBySelf("\\\\attacker\\x\\a.png", ""));
        QVERIFY(mayReadBySelf("\\\\fileserver\\docs\\a.png", "\\\\FileServer\\docs\\notes.md"));
        QVERIFY(!mayReadBySelf("\\\\attacker\\x\\a.png", "\\\\fileserver\\docs\\notes.md"));
    }

    // Embedded are only pictures on this computer: no other files (keys, passwords) and nothing
    // from another computer (its server would get the user's Windows sign-in).
    void embedsOnlyLocalPictures()
    {
        const QString key = test::writeFile(*m_dir, "id_rsa", "-----BEGIN OPENSSH PRIVATE KEY-----\nsecret\n");
        QVERIFY(HtmlPage::dataUri("id_rsa", m_dir->path()).isEmpty());
        QVERIFY(HtmlPage::dataUri(QUrl::fromLocalFile(key).toString(), m_dir->path()).isEmpty());
        QVERIFY(HtmlPage::dataUri("file://server/share/pic.png", m_dir->path()).isEmpty());
        QVERIFY(HtmlPage::dataUri("\\\\server\\share\\pic.png", m_dir->path()).isEmpty());
        QFile::copy(QStringLiteral(WPLUS_SOURCE_DIR "/assets-test/samples/binary/gradient.png"), m_dir->filePath("pic.png"));
        QVERIFY(HtmlPage::dataUri("pic.png", m_dir->path()).startsWith("data:image/png;base64,"));
    }

    void lists()
    {
        QCOMPARE(html("- a\n- b\n  - c\n  - d\n- e\n"),
                 QStringLiteral("<ul>\n<li>a</li>\n<li>b\n<ul>\n<li>c</li>\n<li>d</li>\n</ul></li>\n<li>e</li>\n</ul>\n"));
        QCOMPARE(html("3. three\n4. four\n"), QStringLiteral("<ol start=\"3\">\n<li>three</li>\n<li>four</li>\n</ol>\n"));
        QCOMPARE(html("- [ ] open\n- [x] done\n"),
                 QStringLiteral("<ul class=\"contains-task-list\">\n<li class=\"task-list-item\"><input type=\"checkbox\" disabled> open</li>\n"
                                "<li class=\"task-list-item\"><input type=\"checkbox\" disabled checked> done</li>\n</ul>\n"));
        QCOMPARE(html("- one\n\n- two\n"), QStringLiteral("<ul>\n<li><p>one</p></li>\n<li><p>two</p></li>\n</ul>\n")); // loose
        QCOMPARE(html("* a\nlazy\n* b"), QStringLiteral("<ul>\n<li>a\nlazy</li>\n<li>b</li>\n</ul>\n"));
    }

    void blocks()
    {
        QCOMPARE(html("> quoted\n> > nested\n"),
                 QStringLiteral("<blockquote>\n<p>quoted</p>\n<blockquote>\n<p>nested</p>\n</blockquote>\n</blockquote>\n"));
        QVERIFY(html("> [!WARNING]\n> Careful\n").contains("<div class=\"alert alert-warning\"><p class=\"alert-title\">Warning</p>\n<p>Careful</p>\n</div>"));
        QCOMPARE(html("| Name | Count | Note |\n|:-----|------:|:----:|\n| a \\| b | 1 | `x|y` |\n| c | 22 |\n"),
                 QStringLiteral("<table>\n<thead>\n<tr>\n<th align=\"left\">Name</th>\n<th align=\"right\">Count</th>\n<th align=\"center\">Note</th>\n"
                                "</tr>\n</thead>\n<tbody>\n<tr>\n<td align=\"left\">a | b</td>\n<td align=\"right\">1</td>\n"
                                "<td align=\"center\"><code>x|y</code></td>\n</tr>\n<tr>\n<td align=\"left\">c</td>\n<td align=\"right\">22</td>\n"
                                "<td align=\"center\"></td>\n</tr>\n</tbody>\n</table>\n"));
        QCOMPARE(html("***\n"), QStringLiteral("<hr>\n"));
        QCOMPARE(html("    indented <code>\n"), QStringLiteral("<pre><code>indented &lt;code&gt;</code></pre>\n"));
        QCOMPARE(html("<div align=\"center\">\n<b>raw</b>\n</div>\n"), QStringLiteral("<div align=\"center\">\n<b>raw</b>\n</div>\n"));
        // Fenced code in its language, through the host's highlighter.
        HtmlExportRequest request;
        QString asked;
        request.highlightCode = [&asked](const QString &language, const QString &code) {
            asked = language + "|" + code;
            return QStringLiteral("<span class=\"t2\">x</span>");
        };
        QCOMPARE(html("```json title\n{\"a\": 1}\n```\n", request),
                 QStringLiteral("<pre><code class=\"language-json\"><span class=\"t2\">x</span></code></pre>\n"));
        QCOMPARE(asked, QStringLiteral("json|{\"a\": 1}"));
        QCOMPARE(html("~~~\n<raw> & code\n~~~\n"), QStringLiteral("<pre><code>&lt;raw&gt; &amp; code</code></pre>\n"));
    }

    // <details> with Markdown inside, comments over blank lines.
    void detailsAndComments()
    {
        QCOMPARE(html("<details>\n<summary>More</summary>\n\nSome **bold** text.\n\n</details>\n"),
                 QStringLiteral("<details>\n<summary>More</summary>\n<p>Some <strong>bold</strong> text.</p>\n</details>\n"));
        QCOMPARE(html("<!-- a\n\n# hidden\n\nb -->\n\nShown\n"),
                 QStringLiteral("<!-- a\n\n# hidden\n\nb -->\n<p>Shown</p>\n"));
        QCOMPARE(html(":axe: :+1:\n"), QStringLiteral("<p>\U0001FA93 \U0001F44D</p>\n"));
    }

    void footnotesAndContents()
    {
        const QString out = html("# Title\n\n[TOC]\n\n## One\n\nText[^n] and[^n2].\n\n### Deep\n\n[^n]: The *note*.\n[^n2]: Second.\n");
        QVERIFY2(out.contains("<sup><a href=\"#fn-n\" id=\"fnref-n\">1</a></sup>"), qPrintable(out));
        QVERIFY(out.contains("<sup><a href=\"#fn-n2\" id=\"fnref-n2\">2</a></sup>"));
        QVERIFY(out.contains("<li id=\"fn-n\">The <em>note</em>. <a href=\"#fnref-n\" class=\"footnote-back\">↩</a></li>"));
        QVERIFY(out.contains("<nav class=\"toc\">\n<ul>\n<li><a href=\"#title\">Title</a></li>\n<ul>\n<li><a href=\"#one\">One</a></li>"));
        QVERIFY(out.indexOf("<nav") < out.indexOf("<h2")); // where [TOC] was
        HtmlExportRequest request;
        request.tableOfContents = true;
        QVERIFY(html("# A\n## B\n", request).startsWith("<nav class=\"toc\">"));
    }

    // The window: rendered Markdown with code in color and an embedded image; JSON as source.
    void exportFromTheWindow()
    {
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        QFile::copy(QStringLiteral(WPLUS_SOURCE_DIR "/assets-test/samples/binary/gradient.png"), m_dir->filePath("pic.png"));
        const QString md = test::writeFile(*m_dir, "notes.md",
                                           "# Notes\n\n![pic](pic.png)\n\n```json\n{\"key\": true}\n```\n\n```js\nconst a = 1;\n```\n");
        m_window->openFiles({md});
        HtmlExportChoice choice;
        choice.rendered = true;
        choice.embedImages = true;
        choice.tableOfContents = true;
        QVERIFY(m_window->exportHtml(m_dir->filePath("notes.html"), &choice));
        QFile page(m_dir->filePath("notes.html"));
        QVERIFY(page.open(QIODevice::ReadOnly));
        const QString text = QString::fromUtf8(page.readAll());
        QVERIFY(text.startsWith("<!DOCTYPE html>"));
        QVERIFY(text.contains("<title>Notes</title>"));
        QVERIFY(text.contains("prefers-color-scheme:dark"));
        QVERIFY(text.contains("<img src=\"data:image/png;base64,"));
        QVERIFY(text.contains("<nav class=\"toc\">"));
        QVERIFY2(text.contains(QStringLiteral("<span class=\"t%1\">&quot;key&quot;</span>").arg(int(TokenKind::Key))), qPrintable(text.mid(text.indexOf("<pre"), 300)));
        QVERIFY(text.contains("<code class=\"language-js\"><span")); // JavaScript from the language descriptions

        const QString json = test::writeFile(*m_dir, "data.json", "{\"a\": [1, \"<b>\"]}\n");
        m_window->openFiles({json});
        choice.rendered = true; // not renderable: the source
        choice.lineNumbers = true;
        QVERIFY(m_window->exportHtml(m_dir->filePath("data.html"), &choice));
        QFile source(m_dir->filePath("data.html"));
        QVERIFY(source.open(QIODevice::ReadOnly));
        const QString code = QString::fromUtf8(source.readAll());
        QVERIFY(code.contains("<pre class=\"source\"><code><span class=\"ln\">1</span>"));
        QVERIFY(code.contains("&quot;&lt;b&gt;&quot;"));
        QVERIFY(code.contains(QStringLiteral("<span class=\"t%1\">&quot;a&quot;</span>").arg(int(TokenKind::Key))));
    }

    void languages()
    {
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        const FormatRegistry *formats = m_window->formats();
        for (const auto &[language, id] : std::vector<std::pair<QString, QString>>{
                 {"json", "json"}, {"yml", "yaml"}, {"js", "javascript"}, {"bash", "shell"}, {"py", "python"}, {"html", "html"}, {"css", "css"}}) {
            FormatPlugin *format = HtmlPage::formatForLanguage(formats, language);
            QVERIFY2(format, qPrintable(language));
            QCOMPARE(format->formatId(), id);
        }
        QVERIFY(!HtmlPage::formatForLanguage(formats, "klingon"));
        QVERIFY(HtmlPage::dataUri("https://example.com/a.png", m_dir->path()).isEmpty()); // remote images stay
        QVERIFY(HtmlPage::dataUri("missing.png", m_dir->path()).isEmpty());
    }
};

QTEST_MAIN(TestHtmlExport)
#include "tst_htmlexport.moc"
