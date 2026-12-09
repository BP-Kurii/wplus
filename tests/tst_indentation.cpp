// Indentation: detection from the text and .editorconfig files.

#include "TestUtil.h"
#include "core/Indentation.h"

#include <QDir>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

class TestIndentation : public QObject
{
    Q_OBJECT

private slots:
    void detection()
    {
        QCOMPARE(detectIndentation("a\n\tb\n\t\tc\n"), (Indentation{true, 0}));
        QCOMPARE(detectIndentation("{\n  \"a\": {\n    \"b\": 1\n  }\n}\n"), (Indentation{false, 2}));
        QCOMPARE(detectIndentation("def f():\n    if x:\n        y()\n    return\n"), (Indentation{false, 4}));
        // CRLF, blank lines and block comment continuations (" * ") do not count.
        QCOMPARE(detectIndentation("/**\r\n * doc\r\n */\r\nint f() {\r\n    \r\n    return 0;\r\n}\r\n"),
                 (Indentation{false, 4}));
        // One indented line only: its indentation.
        QCOMPARE(detectIndentation("a:\n   b\n"), (Indentation{false, 3}));
        // Mostly spaces with a few tabs: spaces.
        QCOMPARE(detectIndentation("a\n  b\n    c\n  d\n\te\n"), (Indentation{false, 2}));
        QCOMPARE(detectIndentation("a\nb\n"), std::nullopt);
        QCOMPARE(detectIndentation(""), std::nullopt);
    }

    void globs_data()
    {
        QTest::addColumn<QString>("pattern");
        QTest::addColumn<QString>("path");
        QTest::addColumn<bool>("matches");
        QTest::newRow("star") << "*" << "a/b/c.txt" << true;
        QTest::newRow("ext") << "*.py" << "src/x.py" << true;
        QTest::newRow("ext no") << "*.py" << "src/x.pyc" << false;
        QTest::newRow("with slash") << "src/*.js" << "src/a.js" << true;
        QTest::newRow("with slash deeper") << "src/*.js" << "src/lib/a.js" << false;
        QTest::newRow("double star") << "src/**/*.js" << "src/lib/a.js" << true;
        QTest::newRow("double star no folder") << "src/**/*.js" << "src/a.js" << true;
        QTest::newRow("leading slash") << "/Makefile" << "Makefile" << true;
        QTest::newRow("leading slash deeper") << "/Makefile" << "sub/Makefile" << false;
        QTest::newRow("name anywhere") << "Makefile" << "sub/Makefile" << true;
        QTest::newRow("question") << "?.c" << "a.c" << true;
        QTest::newRow("set") << "[ab].c" << "b.c" << true;
        QTest::newRow("negated set") << "[!ab].c" << "b.c" << false;
        QTest::newRow("braces") << "*.{js,json}" << "a.json" << true;
        QTest::newRow("braces no") << "*.{js,json}" << "a.jsx" << false;
        QTest::newRow("nested braces") << "{a,{b,c}}.txt" << "c.txt" << true;
        QTest::newRow("range") << "file{1..3}.txt" << "file2.txt" << true;
        QTest::newRow("range out") << "file{1..3}.txt" << "file4.txt" << false;
        QTest::newRow("single word braces") << "{a}.txt" << "{a}.txt" << true;
        QTest::newRow("dot literal") << "a.b" << "axb" << false;
    }

    void globs()
    {
        QFETCH(QString, pattern);
        QFETCH(QString, path);
        QFETCH(bool, matches);
        QCOMPARE(EditorConfig::matches(pattern, path), matches);
    }

    void parse()
    {
        const EditorConfig::File file = EditorConfig::parse("# comment\nroot = TRUE\n\n[*]\nIndent_Style = space\n"
                                                            "; another\n[*.md]\ntrim_trailing_whitespace=false\n");
        QVERIFY(file.root);
        QCOMPARE(file.sections.size(), 2);
        QCOMPARE(file.sections[0].pattern, QStringLiteral("*"));
        QCOMPARE(file.sections[0].properties.first(), (std::pair<QString, QString>{"indent_style", "space"}));
        QCOMPARE(file.sections[1].properties.first().second, QStringLiteral("false"));
    }

    // The nearer file wins, root = true stops the search, "unset" removes.
    void filesFromTheFolderUpward()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("project/src"));
        test::writeFile(dir, ".editorconfig", "[*]\nindent_style = tab\ncharset = latin1\n");
        test::writeFile(dir, "project/.editorconfig",
                        "root = true\n[*]\nindent_style = space\nindent_size = 4\nend_of_line = crlf\n"
                        "[src/*.json]\nindent_size = 2\ntrim_trailing_whitespace = true\n");
        test::writeFile(dir, "project/src/.editorconfig", "[*.json]\ninsert_final_newline = true\nend_of_line = unset\n");
        const QString json = dir.filePath("project/src/a.json");
        const QHash<QString, QString> properties = EditorConfig::propertiesFor(json);
        QCOMPARE(properties.value("indent_style"), QStringLiteral("space"));
        QCOMPARE(properties.value("indent_size"), QStringLiteral("2"));
        QVERIFY(!properties.contains("end_of_line")); // unset by the nearest file
        QVERIFY(!properties.contains("charset"));     // above root = true
        const EditorConfig::Settings settings = EditorConfig::settingsFrom(properties);
        QCOMPARE(settings.indentTabs, std::optional<bool>(false));
        QCOMPARE(settings.indentSize, 2);
        QCOMPARE(settings.tabWidth, 2);
        QVERIFY(settings.trimTrailingWhitespace);
        QVERIFY(settings.insertFinalNewline);

        const EditorConfig::Settings text = EditorConfig::settingsFrom(EditorConfig::propertiesFor(dir.filePath("project/b.txt")));
        QCOMPARE(text.indentSize, 4);
        QCOMPARE(text.endOfLine, QStringLiteral("crlf"));
        QVERIFY(!text.trimTrailingWhitespace);
        QVERIFY(EditorConfig::propertiesFor(QString()).isEmpty());
    }

    void indentSizeTab()
    {
        const EditorConfig::Settings settings = EditorConfig::settingsFrom(
            {{"indent_style", "tab"}, {"indent_size", "tab"}, {"tab_width", "8"}});
        QCOMPARE(settings.indentTabs, std::optional<bool>(true));
        QCOMPARE(settings.tabWidth, 8);
        QCOMPARE(settings.indentSize, 8);
    }
};

QTEST_GUILESS_MAIN(TestIndentation)
#include "tst_indentation.moc"
