// Which words of a line are spell checked: text in strings and comments of code,
// all text of prose; references and placeholders are skipped.

#include "TestUtil.h"
#include "spelling/SpellText.h"
#include "plugins/MarkdownPlugin.h"
#include "plugins/XmlPlugin.h"

#include <QtTest>

using namespace wplus;

namespace {

// The words found; tokens mark strings "S…", comments "C…" and variables "V…" by substrings.
QStringList words(const QByteArray &line, const std::vector<Token> &tokens, const SpellScope &scope)
{
    QStringList result;
    for (const SpellWord &word : spellWords(line, Encoding::Utf8, tokens, scope))
        result << word.text;
    return result;
}

Token token(const QByteArray &line, const QByteArray &part, TokenKind kind, qsizetype from = 0)
{
    return {line.indexOf(part, from), part.size(), kind, 0, 0};
}

SpellScope code()
{
    return spellScopeFor(QStringLiteral("csharp"));
}

QStringList highlighted(const FormatPlugin &format, const QByteArray &line)
{
    std::vector<Token> tokens;
    std::unique_ptr<SyntaxHighlighter>(format.createHighlighter())->highlightLine(line, tokens);
    return words(line, tokens, spellScopeFor(format.formatId()));
}

} // namespace

class TestSpellText : public QObject
{
    Q_OBJECT

private slots:
    // The user's examples (2026-11-15).
    void textInStrings()
    {
        const QByteArray line = "MessageBox.Show(\"Das ist ein Fehlerrtext\", \"Title\");";
        QCOMPARE(words(line, {token(line, "\"Das ist ein Fehlerrtext\"", TokenKind::String), token(line, "\"Title\"", TokenKind::String)}, code()),
                 (QStringList{"Das", "ist", "ein", "Fehlerrtext", "Title"}));
        // The method name outside the strings is never checked.
        QVERIFY(!words(line, {}, code()).contains("MessageBox"));
    }

    void referencesAreSkipped()
    {
        for (const QByteArray &value : {QByteArray("\"Enum::Entry1\""), QByteArray("\"$variable\""),
                                        QByteArray("\"$this->property\""), QByteArray("\"user_id\""),
                                        QByteArray("\"ShowDialog\""), QByteArray("\"click\""),
                                        QByteArray("\"application/json\""), QByteArray("\"utf8\"")}) {
            const QByteArray line = "x = " + value + ";";
            QVERIFY2(words(line, {token(line, value, TokenKind::String)}, code()).isEmpty(), value.constData());
        }
    }

    void placeholdersInMixedStrings()
    {
        // PHP: the language marks $username inside the string as a variable.
        const QByteArray php = "$s = \"Hallo $username. Das ist ein Texxt.\";";
        const qsizetype open = php.indexOf('"');
        const qsizetype variable = php.indexOf("$username");
        const qsizetype close = php.lastIndexOf('"');
        std::vector<Token> tokens{{open, variable - open, TokenKind::String, 0, 0},
                                  {variable, 9, TokenKind::Variable, 0, 0},
                                  {variable + 9, close + 1 - variable - 9, TokenKind::String, 0, 0}};
        QCOMPARE(words(php, tokens, code()), (QStringList{"Hallo", "Das", "ist", "ein", "Texxt"}));
        // Without the language's help: the placeholders are still not words.
        const QByteArray line = "\"Datei {0} mit %s Zeilen von ${user} und {$name} am %1\"";
        QCOMPARE(words(line, {token(line, line, TokenKind::String)}, code()), (QStringList{"Datei", "mit", "Zeilen", "von", "und", "am"}));
    }

    // The user's NSIS lines (2026-11-15): paths are not words, and neither is the program of a
    // command line; the text around a path is still checked.
    void pathsAndCommandLines()
    {
        const auto inString = [](const QByteArray &line, const QByteArray &string) {
            return words(line, {token(line, string, TokenKind::String)}, code());
        };
        const QByteArray out = "SetOutPath \"$ROOTDIR\\aidtemp\\datenbank\\\"";
        QCOMPARE(inString(out, out.mid(out.indexOf('"'))), QStringList());
        const QByteArray file = "File \"datenbank\\update_masterdb.php\"";
        QCOMPARE(inString(file, file.mid(file.indexOf('"'))), QStringList());
        const QByteArray exec = "nsExec::Exec 'cmd /C $ROOTDIR\\php\\php.exe -f $ROOTDIR\\aidtemp\\datenbank\\update_masterdb.php $HOSTNAME $DRIVE $KUNDE'";
        QCOMPARE(inString(exec, exec.mid(exec.indexOf('\''))), QStringList());
        const QByteArray mixed = "\"Bitte C:\\Temp\\daten.txt und src/main.cpp prüfen, nicht $ROOTDIR\\aidtemp\"";
        QCOMPARE(inString(mixed, mixed), (QStringList{"Bitte", "und", "prüfen", "nicht"}));
        // Prose: the command before an option.
        QCOMPARE(words("Mit grep -r und find --name suchen", {}, spellScopeFor({})), (QStringList{"Mit", "und", "suchen"}));
    }

    // Grammar: the line with each correction applied, "-" if nothing is found.
    void grammar_data()
    {
        QTest::addColumn<QByteArray>("line");
        QTest::addColumn<QString>("corrected");
        QTest::newRow("repeated") << QByteArray("Das ist ist gut.") << "Das ist gut.";
        QTest::newRow("repeated, any case") << QByteArray("The the end.") << "The end.";
        QTest::newRow("German relative") << QByteArray("Ich weiß, dass die die Antwort kennen.") << "-";
        QTest::newRow("after a comma") << QByteArray("Der Mann, der der Frau hilft.") << "-";
        QTest::newRow("space before comma") << QByteArray("Hallo , Welt") << "Hallo, Welt";
        QTest::newRow("missing space") << QByteArray("Hallo,Welt") << "Hallo, Welt";
        QTest::newRow("decimal") << QByteArray("Es sind 1,5 Liter.") << "-";
        QTest::newRow("two spaces") << QByteArray("Hallo  Welt") << "Hallo Welt";
        QTest::newRow("indentation") << QByteArray("    eingerückt") << "-";
        QTest::newRow("sentence start") << QByteArray("Das Ende. dann weiter") << "Das Ende. Dann weiter";
        QTest::newRow("question") << QByteArray("Wirklich? ja") << "Wirklich? Ja";
        QTest::newRow("abbreviation") << QByteArray("Das ist z. B. ein Test, bzw. eine Probe") << "-";
        QTest::newRow("English abbreviation") << QByteArray("Some tools, e.g. grep, help") << "-";
        QTest::newRow("ordinal") << QByteArray("Am 1. mai geht es los") << "-";
        QTest::newRow("ellipsis") << QByteArray("Warte... und dann") << "-";
        QTest::newRow("doubled comma") << QByteArray("Eins,, zwei") << "Eins, zwei";
        QTest::newRow("doubled dot") << QByteArray("Das Ende..") << "Das Ende.";
        QTest::newRow("number") << QByteArray("Der Wert ist .5 groß") << "-";
    }
    void grammar()
    {
        QFETCH(QByteArray, line);
        QFETCH(QString, corrected);
        std::vector<GrammarIssue> issues = grammarIssues(line, Encoding::Utf8, {}, spellScopeFor({}));
        if (issues.empty()) {
            QCOMPARE(QStringLiteral("-"), corrected);
            return;
        }
        QVERIFY(!issues.front().message.isEmpty() && !issues.front().fix.isEmpty());
        // Applied from the back, so the offsets stay right.
        QByteArray result = line;
        std::sort(issues.begin(), issues.end(), [](const GrammarIssue &a, const GrammarIssue &b) { return a.start > b.start; });
        for (const GrammarIssue &issue : issues)
            result.replace(issue.start, issue.length, issue.replacement.toUtf8());
        QCOMPARE(QString::fromUtf8(result), corrected);
    }

    // In code only text in strings; placeholders and escapes are no grammar mistakes.
    void grammarInCode()
    {
        const QByteArray escapes = "x = \"Zeile eins\\nZeile zwei\";";
        QVERIFY(grammarIssues(escapes, Encoding::Utf8, {token(escapes, escapes.mid(4, escapes.size() - 5), TokenKind::String)}, code()).empty());
        const QByteArray outside = "if (a  ==  b) call(x,y);";
        QVERIFY(grammarIssues(outside, Encoding::Utf8, {}, code()).empty());
        const QByteArray text = "s = \"Das ist ist falsch\";";
        QCOMPARE(grammarIssues(text, Encoding::Utf8, {token(text, text.mid(4, text.size() - 5), TokenKind::String)}, code()).size(),
                 size_t(1));
    }

    void escapesSeparateWords()
    {
        const QByteArray line = "\"Zeile eins\\nZeile zwei\\t\\\"zitiert\\\"\"";
        QCOMPARE(words(line, {token(line, line, TokenKind::String)}, code()),
                 (QStringList{"Zeile", "eins", "Zeile", "zwei", "zitiert"}));
    }

    void commentsWithoutCode()
    {
        const QByteArray line = "// TODO: check the getValue() of https://x.org and user_name, see obj.prop";
        QCOMPARE(words(line, {token(line, line, TokenKind::Comment)}, code()), (QStringList{"check", "the", "of", "and", "see"}));
    }

    void prose()
    {
        MarkdownFormat markdown;
        QCOMPARE(highlighted(markdown, "Siehe `code` und [Link](http://a.b) für **Details**."),
                 (QStringList{"Siehe", "und", "Link", "für", "Details"}));
        QCOMPARE(highlighted(markdown, "# Überschrift mit HTTP und Fehlerr"), (QStringList{"Überschrift", "mit", "und", "Fehlerr"}));
        // Chinese is never checked.
        QCOMPARE(words("中文 Text", {}, spellScopeFor({})), QStringList{"Text"});
    }

    void xmlTextAndAttributes()
    {
        XmlFormat xml(false);
        QCOMPARE(highlighted(xml, "<a title=\"Hallo Welt\" id=\"main-nav\">Mein Text</a>"),
                 (QStringList{"Hallo", "Welt", "Mein", "Text"}));
    }

    void byteOffsets()
    {
        const QByteArray line = "Grüße, Welt!";
        const std::vector<SpellWord> found = spellWords(line, Encoding::Utf8, {}, spellScopeFor({}));
        QCOMPARE(found.size(), size_t(2));
        QCOMPARE(found[0].start, qsizetype(0));
        QCOMPARE(found[0].length, qsizetype(QByteArray("Grüße").size()));
        QCOMPARE(found[1].start, qsizetype(line.indexOf("Welt")));
        QCOMPARE(found[1].length, qsizetype(4));
    }
};

QTEST_MAIN(TestSpellText)
#include "tst_spelltext.moc"
