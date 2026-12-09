// The "HTTP headers" format: highlighting of status and request lines
// and headers, detection, messages as sections, errors, the path and the display breaks
// of long values.

#include "plugins/HttpHeadersPlugin.h"

#include <QtTest>

using namespace wplus;

namespace {

QString kinds(const QByteArray &line)
{
    std::vector<Token> tokens;
    std::unique_ptr<SyntaxHighlighter>(HttpHeadersFormat().createHighlighter())->highlightLine(line, tokens);
    static const char *names[] = {"plain", "key", "string", "number", "bool", "null", "bracket", "punct", "comment",
                                  "section", "tag", "attr", "invalid", "heading", "link"};
    QStringList list;
    for (const Token &token : tokens)
        list << QString::fromUtf8(line.mid(token.start, token.length)) + QLatin1Char('=') + QLatin1String(names[int(token.kind)]);
    return list.join(QLatin1Char(' '));
}

std::vector<qsizetype> breaksOf(const QByteArray &line)
{
    std::vector<LineBreak> breaks;
    HttpHeadersFormat().formatLine(line, {}, breaks);
    std::vector<qsizetype> offsets;
    for (const LineBreak &b : breaks)
        offsets.push_back(b.offset);
    return offsets;
}

} // namespace

class TestHttpHeaders : public QObject
{
    Q_OBJECT

private slots:
    void highlighting()
    {
        QCOMPARE(kinds("HTTP/1.1 200 OK"), QStringLiteral("HTTP/1.1=tag 200=number OK=string"));
        QCOMPARE(kinds("HTTP/2 404 Not Found\r"), QStringLiteral("HTTP/2=tag 404=invalid Not Found=string"));
        QCOMPARE(kinds("GET https://x.example/a?b=1 HTTP/1.1"), QStringLiteral("GET=tag https://x.example/a?b=1=link HTTP/1.1=tag"));
        QCOMPARE(kinds("Content-Type: application/json; charset=utf-8"),
                 QStringLiteral("Content-Type=key :=punct application/json=string ;=punct charset=attr ==punct utf-8=string"));
        QCOMPARE(kinds("Content-Length: 42"), QStringLiteral("Content-Length=key :=punct 42=number"));
        QCOMPARE(kinds("X-List: \"a,b\", c"), QStringLiteral("X-List=key :=punct \"a,b\"=string ,=punct c=string"));
        QCOMPARE(kinds("{\"body\": 1}"), QString()); // not a header line
        QVERIFY(kinds("HTTP/1.1 200 OK").size() > 0);
        std::vector<Token> tokens;
        std::unique_ptr<SyntaxHighlighter>(HttpHeadersFormat().createHighlighter())->highlightLine("HTTP/1.1 200 OK", tokens);
        QVERIFY(tokens.front().style & StyleBold);
    }

    void detection()
    {
        HttpHeadersFormat format;
        QCOMPARE(format.detect("response.headers", ""), 100);
        QCOMPARE(format.detect("x.txt", "HTTP/1.1 200 OK\r\nServer: nginx\r\n"), 90);
        QCOMPARE(format.detect("", "POST /api HTTP/1.1\nHost: x\n"), 90);
        QCOMPARE(format.detect("x.txt", "Hello world\nfoo: bar\n"), 0);
        QCOMPARE(format.detect("", "GET something\n"), 0); // no HTTP version: not taken for headers
        QVERIFY(HttpHeadersFormat::isStartLine("HTTP/1.0 301 Moved Permanently"));
        QVERIFY(!HttpHeadersFormat::isStartLine("Location: /x"));
    }

    void structure()
    {
        const QByteArray text = "HTTP/1.1 301 Moved\r\nLocation: /new\r\n\r\n"
                                "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nSet-Cookie: a=1;\r\n path=/\r\nbroken line\r\n\r\n"
                                "<html>not checked</html>\r\n";
        std::atomic_bool cancelled = false;
        const StructureTree tree = HttpHeadersFormat().analyze(text, cancelled);
        QCOMPARE(tree.nodes.size(), size_t(5));
        QCOMPARE(tree.nodes[0].kind, StructureNode::Kind::Section);
        QCOMPARE(tree.nodes[0].childCount, 1);
        QCOMPARE(tree.nodes[2].kind, StructureNode::Kind::Section);
        QCOMPARE(tree.nodes[2].childCount, 2);
        // The continuation line belongs to Set-Cookie.
        QCOMPARE(text.mid(tree.nodes[4].start, tree.nodes[4].end - tree.nodes[4].start), QByteArray("a=1;\r\n path=/"));
        QCOMPARE(tree.errors.size(), size_t(1));
        QCOMPARE(text.mid(tree.errors[0].offset, tree.errors[0].length), QByteArray("broken line"));
        const auto read = [&text](qint64 start, qint64 length) { return text.mid(start, length); };
        QCOMPARE(HttpHeadersFormat().path(tree, 3, read), QStringLiteral("HTTP/1.1 200 OK › Content-Type"));
        QCOMPARE(HttpHeadersFormat().path(tree, 0, read), QStringLiteral("HTTP/1.1 301 Moved"));
    }

    void longValuesAreBroken()
    {
        QVERIFY(breaksOf("Set-Cookie: a=1; path=/").empty()); // short: one row
        const QByteArray cookie = "Set-Cookie: session=" + QByteArray(60, 'x') + "; Path=/; Expires=Wed, 21 Oct 2026 07:28:00 GMT; Secure; HttpOnly";
        const std::vector<qsizetype> b = breaksOf(cookie);
        QCOMPARE(b.size(), size_t(4)); // at the semicolons, not at the comma of the date
        QCOMPARE(cookie.mid(b[0], 5), QByteArray("Path="));
        QCOMPARE(cookie.mid(b[3]), QByteArray("HttpOnly"));
        const QByteArray list = "Accept: " + QByteArray("text/html, application/xhtml+xml, application/xml;q=0.9")
                                + ", image/avif, image/webp, */*;q=0.8, " + QByteArray(30, 'z');
        // With semicolons in it the value breaks at them (q-values); a long list without
        // semicolons breaks at its commas.
        QVERIFY(!breaksOf(list).empty());
        const QByteArray vary = "Vary: " + QByteArray("Accept-Encoding, Origin, Access-Control-Request-Method, ")
                                + "Access-Control-Request-Headers, Authorization, Cookie";
        QCOMPARE(breaksOf(vary).size(), size_t(5));
        QVERIFY(breaksOf("HTTP/1.1 200 " + QByteArray(120, 'A')).empty()); // not a header line
    }
};

QTEST_GUILESS_MAIN(TestHttpHeaders)
#include "tst_httpheaders.moc"
