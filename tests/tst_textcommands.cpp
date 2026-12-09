// Edit > Comment: line and block comments with a format's markers, as text edits.

#include "TestUtil.h"
#include "editor/TextCommands.h"

#include <QtTest>

using namespace wplus;

namespace {

const CommentSyntax kSlashes{QStringLiteral("//"), QStringLiteral("/*"), QStringLiteral("*/")};
const CommentSyntax kHash{QStringLiteral("#"), {}, {}};
const CommentSyntax kXml{{}, QStringLiteral("<!--"), QStringLiteral("-->")};

// Applies an action; "[" and "]" in `text` mark the selection ("|" the caret), and the result
// shows the new selection the same way. "-" means: nothing to do.
QString runCommand(const QString &marked, const std::function<std::optional<FormatEdit>(const FormatRequest &)> &command)
{
    QByteArray text = marked.toUtf8();
    qsizetype start = text.indexOf('[');
    qsizetype end = -1;
    if (start >= 0) {
        text.remove(start, 1);
        end = text.indexOf(']');
        text.remove(end, 1);
    } else {
        start = end = text.indexOf('|');
        text.remove(start, 1);
    }
    FormatRequest request;
    request.text = text;
    request.selectionStart = start;
    request.selectionEnd = end;
    request.lineEnding = "\n";
    const std::optional<FormatEdit> edit = command(request);
    if (!edit)
        return QStringLiteral("-");
    QByteArray result = edit->replacement;
    if (edit->selectionStart == edit->selectionEnd) {
        result.insert(edit->selectionStart, '|');
    } else {
        result.insert(edit->selectionEnd, ']');
        result.insert(edit->selectionStart, '[');
    }
    return QString::fromUtf8(result);
}

QString run(const QString &marked, const CommentSyntax &syntax, CommentAction action)
{
    return runCommand(marked, [&](const FormatRequest &request) { return commentLines(request, syntax, action); });
}

QString run(const QString &marked, LineAction action)
{
    return runCommand(marked, [action](const FormatRequest &request) { return editLineBlock(request, action); });
}

QString sorted(const QString &marked, bool descending = false)
{
    return runCommand(marked, [descending](const FormatRequest &request) {
        return sortLines(request, [descending](QByteArrayView a, QByteArrayView b) { return descending ? b < a : a < b; });
    });
}

} // namespace

class TestTextCommands : public QObject
{
    Q_OBJECT

private slots:
    void toggleAddsAtTheSmallestIndentation()
    {
        // Blank lines stay as they are; deeper lines keep their extra indentation.
        QCOMPARE(run("[  a\n    b\n\n  c]", kSlashes, CommentAction::Toggle),
                 QStringLiteral("[  // a\n  //   b\n\n  // c]"));
    }

    void toggleRemovesWhenEveryLineIsCommented()
    {
        QCOMPARE(run("[  // a\n  //   b\n\n  // c]", kSlashes, CommentAction::Toggle),
                 QStringLiteral("[  a\n    b\n\n  c]"));
        // One line not commented: the toggle comments all of them.
        QCOMPARE(run("[# a\nb]", kHash, CommentAction::Toggle), QStringLiteral("[# # a\n# b]"));
    }

    void theCaretMovesWithTheText()
    {
        QCOMPARE(run("|abc", kHash, CommentAction::Toggle), QStringLiteral("# |abc"));
        QCOMPARE(run("ab|c", kHash, CommentAction::Toggle), QStringLiteral("# ab|c"));
        QCOMPARE(run("# ab|c", kHash, CommentAction::Toggle), QStringLiteral("ab|c"));
        QCOMPARE(run("#|abc", kHash, CommentAction::Remove), QStringLiteral("|abc"));
    }

    void crlfLinesKeepTheirEndings()
    {
        QCOMPARE(run("[a\r\nb]", kHash, CommentAction::Add), QStringLiteral("[# a\r\n# b]"));
        QCOMPARE(run("[<a/>\r\n<b/>]", kXml, CommentAction::Add), QStringLiteral("[<!-- <a/> -->\r\n<!-- <b/> -->]"));
    }

    void removeOnlyWhereCommented()
    {
        QCOMPARE(run("[// a\nb\n//c]", kSlashes, CommentAction::Remove), QStringLiteral("[a\nb\nc]"));
        QCOMPARE(run("[a\nb]", kSlashes, CommentAction::Remove), QStringLiteral("-"));
    }

    // Formats with block comments only (XML, HTML, Markdown): each line between the markers.
    void blockMarkersForLines()
    {
        QCOMPARE(run("[  <a/>\n  <b/>]", kXml, CommentAction::Toggle), QStringLiteral("[  <!-- <a/> -->\n  <!-- <b/> -->]"));
        QCOMPARE(run("[  <!-- <a/> -->\n  <!-- <b/> -->]", kXml, CommentAction::Toggle), QStringLiteral("[  <a/>\n  <b/>]"));
        QCOMPARE(run("|abc", CommentSyntax{}, CommentAction::Toggle), QStringLiteral("-"));
    }

    void blockComment()
    {
        // The selection between the markers, selected afterwards.
        QCOMPARE(run("x = [1;] y = 2;", kSlashes, CommentAction::Block), QStringLiteral("x = [/* 1; */] y = 2;"));
        // No selection: the caret's line without its indentation.
        QCOMPARE(run("  ab|c\nd", kSlashes, CommentAction::Block), QStringLiteral("  [/* abc */]\nd"));
        // Only line comments (YAML): the lines get them instead.
        QCOMPARE(run("[a]", kHash, CommentAction::Block), QStringLiteral("[# a]"));
    }

    void removeBlockComment()
    {
        QCOMPARE(run("a /* b| */ c", kSlashes, CommentAction::RemoveBlock), QStringLiteral("a b| c"));
        QCOMPARE(run("x = [/* 1; */] y", kSlashes, CommentAction::RemoveBlock), QStringLiteral("x = [1;] y"));
        QCOMPARE(run("[<!--\n<a/>\n-->]", kXml, CommentAction::RemoveBlock), QStringLiteral("[\n<a/>\n]"));
        QCOMPARE(run("a| b", kSlashes, CommentAction::RemoveBlock), QStringLiteral("-"));
    }

    // ---- line operations

    void duplicateLines()
    {
        QCOMPARE(run("a\nb|c\nd", LineAction::Duplicate), QStringLiteral("a\nbc\nb|c\nd"));
        QCOMPARE(run("a\nb|c", LineAction::Duplicate), QStringLiteral("a\nbc\nb|c")); // the last line gets an ending
        QCOMPARE(run("[a\nb]\nc", LineAction::Duplicate), QStringLiteral("a\nb\n[a\nb]\nc"));
        QCOMPARE(run("[a\nb\n]c", LineAction::Duplicate), QStringLiteral("a\nb\n[a\nb\n]c")); // whole lines
        QCOMPARE(run("x|\r\ny", LineAction::Duplicate), QStringLiteral("x\r\nx|\r\ny"));
    }

    void moveLines()
    {
        QCOMPARE(run("a\nb|c\nd", LineAction::MoveUp), QStringLiteral("b|c\na\nd"));
        QCOMPARE(run("a|\nb", LineAction::MoveUp), QStringLiteral("-"));
        QCOMPARE(run("a\nb|", LineAction::MoveUp), QStringLiteral("b|\na")); // endings stay in place
        QCOMPARE(run("x\n[a\nb\n]y", LineAction::MoveUp), QStringLiteral("[a\nb\n]x\ny"));
        QCOMPARE(run("a|b\nc\nd", LineAction::MoveDown), QStringLiteral("c\na|b\nd"));
        QCOMPARE(run("a|\nb", LineAction::MoveDown), QStringLiteral("b\na|"));
        QCOMPARE(run("a\nb|", LineAction::MoveDown), QStringLiteral("-"));
        // Mixed endings stay where they were: a file keeps its bytes per position.
        QCOMPARE(run("a|\r\nb\nc", LineAction::MoveDown), QStringLiteral("b\r\na|\nc"));
    }

    void joinLines()
    {
        QCOMPARE(run("a  |\n   b\nc", LineAction::Join), QStringLiteral("a| b\nc")); // with the next line
        QCOMPARE(run("[a\nb\nc]\nd", LineAction::Join), QStringLiteral("[a b c]\nd"));
        QCOMPARE(run("a|\n\nb", LineAction::Join), QStringLiteral("a|\nb"));
        QCOMPARE(run("a\nb|", LineAction::Join), QStringLiteral("-"));
    }

    void removeDuplicateLines()
    {
        QCOMPARE(run("[b\na\nb\nc\na]", LineAction::RemoveDuplicates), QStringLiteral("[b\na\nc]"));
        QCOMPARE(run("[x\nx\n]y", LineAction::RemoveDuplicates), QStringLiteral("[x]\ny"));
        QCOMPARE(run("[a\nb]", LineAction::RemoveDuplicates), QStringLiteral("-"));
    }

    void trimTrailingSpace()
    {
        QCOMPARE(run("[a  \nb\t\nc ]", LineAction::TrimTrailing), QStringLiteral("[a\nb\nc]"));
        QCOMPARE(run("a |\nb ", LineAction::TrimTrailing), QStringLiteral("a|\nb ")); // only the caret's line
        QCOMPARE(run("a|\nb ", LineAction::TrimTrailing), QStringLiteral("-"));
    }

    // tab width 4.
    void tabsAndSpaces()
    {
        const auto tabs = [](const QString &marked, TabConversion conversion) {
            return runCommand(marked, [conversion](const FormatRequest &request) {
                return convertTabs(request, conversion, 4, true);
            });
        };
        QCOMPARE(tabs("[\ta\tb\n  \tc]", TabConversion::LeadingTabsToSpaces), QStringLiteral("[    a\tb\n    c]"));
        QCOMPARE(tabs("[\ta\tb\nä\tc]", TabConversion::AllTabsToSpaces), QStringLiteral("[    a   b\nä   c]")); // ä is one column
        QCOMPARE(tabs("[      a\n\t  b\n c]", TabConversion::LeadingSpacesToTabs), QStringLiteral("[\t  a\n\t  b\n c]"));
        QCOMPARE(tabs("[a\nb]", TabConversion::AllTabsToSpaces), QStringLiteral("-"));
        // The caret keeps its place in the text.
        QCOMPARE(tabs("\tab|c", TabConversion::LeadingTabsToSpaces), QStringLiteral("    ab|c"));
    }

    void sortLinesKeepsEndingsInPlace()
    {
        QCOMPARE(sorted("[c\na\nb]"), QStringLiteral("[a\nb\nc]"));
        QCOMPARE(sorted("[c\na\nb]", true), QStringLiteral("[c\nb\na]"));
        QCOMPARE(sorted("[b\r\na]"), QStringLiteral("[a\r\nb]"));
        QCOMPARE(sorted("[a\nb\n]c"), QStringLiteral("-")); // already sorted (c is not selected)
        QCOMPARE(sorted("a|b"), QStringLiteral("-"));
    }
};

QTEST_MAIN(TestTextCommands)
#include "tst_textcommands.moc"
