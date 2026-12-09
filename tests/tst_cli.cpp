// The command line: parsing, the help and schema from the one command table, CLI.md
// current, text answers, and lines/columns as people count them.
#include "cli/CliSpec.h"
#include "core/Document.h"
#include "core/TextPosition.h"

#include <QFile>
#include <QJsonArray>
#include <QTest>

using namespace wplus;
using namespace wplus::cli;

class CliTest : public QObject
{
    Q_OBJECT

private slots:
    void recognizesCommandLines()
    {
        QVERIFY(isCommandLine({"doc", "read"}));
        QVERIFY(isCommandLine({"context"}));
        QVERIFY(isCommandLine({"--version"}));
        QVERIFY(isCommandLine({"-h"}));
        QVERIFY(!isCommandLine({}));
        QVERIFY(!isCommandLine({"notes.txt"}));
        QVERIFY(!isCommandLine({"--new-window", "a.txt"}));
        QVERIFY(!isCommandLine({"/home/user/doc"})); // a path, not the word
    }

    void parsesWordsOptionsAndValues()
    {
        Parsed p = parse({"doc", "read", "--lines", "3-5", "--doc", "2", "--json"}, {});
        QVERIFY2(p.error.isEmpty(), qPrintable(p.error));
        QCOMPARE(p.command->id, QStringLiteral("doc.read"));
        QCOMPARE(p.args.value("lines").toString(), QStringLiteral("3-5"));
        QCOMPARE(p.args.value("doc").toString(), QStringLiteral("2"));
        QVERIFY(p.json);

        p = parse({"edit", "caret", "--line=12", "--column", "4"}, {});
        QVERIFY(p.error.isEmpty());
        QCOMPARE(p.args.value("line").toInteger(), 12);
        QCOMPARE(p.args.value("column").toInteger(), 4);

        p = parse({"edit", "scroll", "--by", "-5"}, {});
        QVERIFY(p.error.isEmpty());
        QCOMPARE(p.args.value("by").toInteger(), -5);

        p = parse({"doc", "open", "a.txt", "--readonly"}, {});
        QCOMPARE(p.args.value("path").toString(), QStringLiteral("a.txt"));
        QCOMPARE(p.args.value("readonly").toBool(), true);

        // "-" reads standard input.
        p = parse({"edit", "insert", "-"}, [] { return QStringLiteral("from stdin\n"); });
        QCOMPARE(p.args.value("text").toString(), QStringLiteral("from stdin\n"));

        p = parse({"run", "wrapOff", "--timeout", "5", "--no-start"}, {});
        QCOMPARE(p.command->id, QStringLiteral("run"));
        QCOMPARE(p.timeoutMs, 5000);
        QVERIFY(p.noStart);

        p = parse({"--version"}, {});
        QCOMPARE(p.command->id, QStringLiteral("version"));
        p = parse({"help", "doc", "read"}, {});
        QCOMPARE(p.helpTopic, QStringLiteral("doc read"));
    }

    void usageMistakes_data()
    {
        QTest::addColumn<QStringList>("arguments");
        QTest::newRow("unknown") << QStringList{"doc", "frobnicate"};
        QTest::newRow("missing value") << QStringList{"doc", "read", "--lines"};
        QTest::newRow("unknown option") << QStringList{"doc", "read", "--colour", "x"};
        QTest::newRow("not a number") << QStringList{"edit", "caret", "--line", "ten"};
        QTest::newRow("missing positional") << QStringList{"doc", "open"};
        QTest::newRow("too many") << QStringList{"doc", "open", "a", "b"};
        QTest::newRow("--doc where none") << QStringList{"doc", "list", "--doc", "1"};
        QTest::newRow("bad timeout") << QStringList{"context", "--timeout", "0"};
    }
    void usageMistakes()
    {
        QFETCH(QStringList, arguments);
        const Parsed p = parse(arguments, {});
        QVERIFY(!p.error.isEmpty());
    }

    void helpAndSchemaDescribeEveryCommand()
    {
        const QString help = helpText();
        const QJsonArray schemaCommands = schema().value("commands").toArray();
        QCOMPARE(schemaCommands.size(), qsizetype(commands().size()));
        for (const Command &command : commands()) {
            QVERIFY2(help.contains(command.words()), qPrintable(command.id));
            QVERIFY2(!command.summary.isEmpty(), qPrintable(command.id));
            QVERIFY(helpText(command.words()).startsWith(QStringLiteral("Usage: wplus ") + command.words()));
        }
        QVERIFY(helpText("doc nothing").startsWith("Unknown command"));
    }

    // CLI.md is generated from the table: regenerate with "wplus commands --markdown > CLI.md".
    void cliMarkdownIsCurrent()
    {
        QFile file(QStringLiteral(WPLUS_SOURCE_DIR "/CLI.md"));
        QVERIFY2(file.open(QIODevice::ReadOnly), "CLI.md is missing");
        const QString onDisk = QString::fromUtf8(file.readAll()).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        QVERIFY2(onDisk == markdown(), "CLI.md is out of date: run \"wplus commands --markdown > CLI.md\"");
    }

    void textAnswers()
    {
        QCOMPARE(formatText(QJsonObject{{"text", "line 1\nline 2"}, {"from", 1}}), QStringLiteral("line 1\nline 2\n"));
        QCOMPARE(formatText(QJsonObject{{"modified", true}, {"size", 12}}), QStringLiteral("modified: yes\nsize: 12\n"));
        const QString list = formatText(QJsonObject{{"tabs", QJsonArray{QJsonObject{{"index", 0}, {"name", "a.txt"}}}}});
        QCOMPARE(list, QStringLiteral("tabs:\n  index=0  name=a.txt\n"));
    }

    void linesAndColumnsAsPeopleCountThem()
    {
        // "ä" is two bytes, "é" one character of two code points (a grapheme cluster).
        Document document;
        document.insert(0, QByteArray("ab\n\xc3\xa4x\ne\xcc\x81z\r\nlast"));
        QCOMPARE(offsetOfLineColumn(document, 1, 1), 0);
        QCOMPARE(offsetOfLineColumn(document, 1, 3), 2);   // end of "ab"
        QCOMPARE(offsetOfLineColumn(document, 1, 99), 2);  // beyond: the line's end
        QCOMPARE(offsetOfLineColumn(document, 2, 2), 5);   // after "ä"
        QCOMPARE(offsetOfLineColumn(document, 3, 2), 10);  // after "é" (3 bytes)
        QCOMPARE(lineEndOffset(document, 3), 11);          // before "\r\n"
        QCOMPARE(offsetOfLineColumn(document, 99, 1), document.size());
        QCOMPARE(lineColumnOf(document, 5), (std::pair<qint64, qint64>{2, 2}));
        QCOMPARE(lineColumnOf(document, 10), (std::pair<qint64, qint64>{3, 2}));
        QCOMPARE(lineColumnOf(document, 0), (std::pair<qint64, qint64>{1, 1}));
        QCOMPARE(lineColumnOf(document, document.size()), (std::pair<qint64, qint64>{4, 5}));
    }
};

QTEST_GUILESS_MAIN(CliTest)
#include "tst_cli.moc"
