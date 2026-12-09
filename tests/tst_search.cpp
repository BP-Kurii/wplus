#include "TestUtil.h"
#include "core/Document.h"
#include "core/SearchJob.h"
#include "core/LineDecoder.h"
#include "core/TextSearch.h"

#include <QDir>
#include <QSignalSpy>
#include <QtTest>

using namespace wplus;
using Mode = SearchQuery::Mode;

namespace {

SearchPattern compile(const QString &text, Mode mode = Mode::Normal, bool matchCase = false, bool wholeWord = false)
{
    QString error;
    const auto pattern = SearchPattern::compile({text, mode, matchCase, wholeWord}, &error);
    if (!pattern)
        qFatal("cannot compile %s: %s", qPrintable(text), qPrintable(error));
    return *pattern;
}

} // namespace

class TestSearch : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_files = 0;

    PieceTable text(const QByteArray &content)
    {
        return PieceTable(FileSource::open(test::writeFile(m_dir, QStringLiteral("s%1.txt").arg(m_files++), content)));
    }

    // All matches as "offset:length@line".
    static QStringList matches(const PieceTable &text, const SearchPattern &pattern, qint64 from = 0, qint64 to = -1)
    {
        QStringList result;
        TextSearch::forEachMatch(text, pattern, from, to < 0 ? text.size() : to, [&](const SearchMatch &match) {
            result << QStringLiteral("%1:%2@%3").arg(match.offset).arg(match.length).arg(match.line);
            return true;
        });
        return result;
    }

    // The obvious way: line by line, case folded by hand, whole words checked by hand.
    static QStringList naiveMatches(const QByteArray &content, const QByteArray &needle, bool matchCase, bool wholeWord,
                                    qint64 from, qint64 to)
    {
        const auto fold = [matchCase](QByteArray bytes) { return matchCase ? bytes : bytes.toLower(); };
        const QByteArray haystack = fold(content);
        const QByteArray pattern = fold(needle);
        QStringList result;
        qint64 line = 0;
        qint64 lineCounted = 0;
        for (qsizetype i = haystack.indexOf(pattern); i >= 0; i = haystack.indexOf(pattern, i + pattern.size())) {
            if (wholeWord && (isWordByte(content, i - 1) || isWordByte(content, i + pattern.size())))
                continue;
            if (i < from)
                continue;
            if (i >= to)
                break;
            line += content.mid(lineCounted, i - lineCounted).count('\n');
            lineCounted = i;
            result << QStringLiteral("%1:%2@%3").arg(i).arg(pattern.size()).arg(line);
        }
        return result;
    }

private slots:
    // The block-wise literal search (4 MB blocks) against the obvious way, across block borders.
    void blockSearchMatchesTheNaiveSearch()
    {
        QRandomGenerator rng(2026);
        QByteArray content;
        content.reserve(9 * 1024 * 1024 + 100);
        const QByteArray words[] = {"needle", "Needle", "NEEDLE", "needles", "a_needle", "hay", "stack", " ", " ", "\n",
                                    "\r\n", "x"};
        const QByteArray filler = "the quick brown fox jumps over the lazy dog ";
        while (content.size() < 9 * 1024 * 1024) // one piece in 40 is a word of interest
            content += rng.bounded(40) == 0 ? words[rng.bounded(int(std::size(words)))] : filler;
        content += QByteArray(5 * 1024 * 1024, 'y') + "needle at the end of a 5 MB line"; // an over-long line
        const PieceTable piece = text(content);
        const qint64 size = content.size();
        for (const bool matchCase : {false, true}) {
            for (const bool wholeWord : {false, true}) {
                const SearchPattern pattern = compile("needle", Mode::Normal, matchCase, wholeWord);
                QCOMPARE(matches(piece, pattern), naiveMatches(content, "needle", matchCase, wholeWord, 0, size));
                const qint64 from = 4 * 1024 * 1024 - 3; // around the first block border
                const qint64 to = size - 1000;
                // Line numbers count from the line containing `from`.
                QStringList expected = naiveMatches(content, "needle", matchCase, wholeWord, from, to);
                const qint64 base = content.left(from).count('\n');
                for (QString &match : expected) {
                    const auto parts = match.split('@');
                    match = parts[0] + QLatin1Char('@') + QString::number(parts[1].toLongLong() - base);
                }
                QCOMPARE(matches(piece, pattern, from, to), expected);
            }
        }
    }

    void blockSearchSpeed()
    {
        QByteArray content;
        for (int i = 0; content.size() < 64 * 1024 * 1024; ++i)
            content += "2026-11-10 08:00:00.000 INFO [worker-3] Processed request #" + QByteArray::number(i) + "\n";
        content += "the needle in the haystack\n";
        const PieceTable piece = PieceTable::fromBytes(content);
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(matches(piece, compile("NEEDLE")).size(), 1);
        qInfo("64 MB, ignoring case: %lld ms", timer.elapsed());
        timer.restart();
        QCOMPARE(matches(piece, compile("needle", Mode::Normal, true, true)).size(), 1);
        qInfo("64 MB, case and whole word: %lld ms", timer.elapsed());
    }

    void emptyPatternIsAnError()
    {
        QString error;
        QVERIFY(!SearchPattern::compile({}, &error));
        QVERIFY(!error.isEmpty());
    }

    void normalSearchFindsAllMatchesWithLineNumbers()
    {
        const PieceTable t = text("foo bar\nbar foo\r\nfoofoo");
        QCOMPARE(matches(t, compile("foo")), (QStringList{"0:3@0", "12:3@1", "17:3@2", "20:3@2"}));
    }

    void caseIsIgnoredUnlessRequested()
    {
        const PieceTable t = text("Straße STRASSE Äpfel äpfel");
        QCOMPARE(matches(t, compile("strasse")).size(), 1);       // ASCII folding; ß is not SS
        QCOMPARE(matches(t, compile("äpfel")).size(), 2);         // Unicode folding via regex
        QCOMPARE(matches(t, compile("äpfel", Mode::Normal, true)).size(), 1);
    }

    void wholeWordRespectsUmlauts()
    {
        const PieceTable t = text("cat concat cat_x cät cat");
        QCOMPARE(matches(t, compile("cat", Mode::Normal, false, true)), (QStringList{"0:3@0", "22:3@0"}));
    }

    void extendedEscapes()
    {
        const PieceTable t = text(QByteArray("a\tb\r\nc\0d \xE4", 10));
        QCOMPARE(matches(t, compile("\\t", Mode::Extended)), QStringList{"1:1@0"});
        QCOMPARE(matches(t, compile("b\\r\\nc", Mode::Extended)), QStringList{"2:4@0"}); // across lines
        QCOMPARE(matches(t, compile("\\0", Mode::Extended)), QStringList{"6:1@1"});
        QCOMPARE(matches(t, compile("\\xE4", Mode::Extended)), QStringList{"9:1@1"}); // an invalid UTF-8 byte
        QCOMPARE(matches(t, compile("d\\s", Mode::Extended)), QStringList{"7:2@1"});
    }

    void hexBytesWithWildcards()
    {
        QByteArray data = QByteArray::fromHex("00FFD8FFE0001000FFD8FFE1FFD8FFE0");
        data += "\nFF D8 text";
        const PieceTable t = text(data);
        QCOMPARE(matches(t, compile("FF D8 FF E0", Mode::Hex)), (QStringList{"1:4@0", "12:4@0"}));
        QCOMPARE(matches(t, compile("ffd8ff??", Mode::Hex)), (QStringList{"1:4@0", "8:4@0", "12:4@0"}));
        QCOMPARE(matches(t, compile("?? D8 FF E1", Mode::Hex)), QStringList{"8:4@0"});
        QCOMPARE(matches(t, compile("0x46 0x46", Mode::Hex, false, true)), QStringList{"17:2@1"}); // "FF" as text; case and words do not apply
        // The same as the obvious search, also with a wildcard near the end.
        QByteArray random = test::randomBytes(*QRandomGenerator::global(), 200000);
        const PieceTable r = text(random);
        const QStringList found = matches(r, compile("41 ?? 42", Mode::Hex));
        int naive = 0;
        for (qsizetype i = 0; i + 2 < random.size(); ++i)
            naive += random[i] == 'A' && random[i + 2] == 'B' ? 1 : 0;
        QCOMPARE(found.size(), naive);
        QString error;
        QVERIFY(!SearchPattern::compile({QStringLiteral("FF D"), Mode::Hex}, &error));
        QVERIFY(!SearchPattern::compile({QStringLiteral("?? ??"), Mode::Hex}, &error));
        QVERIFY(!SearchPattern::compile({QStringLiteral("GG"), Mode::Hex}, &error));
        QVERIFY(error.contains("hex"));
        QCOMPARE(compile("FF ?? 00", Mode::Hex).replacement(QStringLiteral("0A 0B"), {}), QByteArray::fromHex("0A0B"));

        // The signature tools' spellings: a lone "?" (IDA, x64dbg) and half bytes.
        QCOMPARE(matches(t, compile("FF D8 ? E1", Mode::Hex)), QStringList{"8:4@0"});
        QCOMPARE(matches(t, compile("FF D8 FF E?", Mode::Hex)), (QStringList{"1:4@0", "8:4@0", "12:4@0"}));
        QCOMPARE(matches(t, compile("?F D8", Mode::Hex)), (QStringList{"1:2@0", "8:2@0", "12:2@0"}));
        QCOMPARE(matches(t, compile("E? 00 1?", Mode::Hex)), QStringList{"4:3@0"});
        QVERIFY(!SearchPattern::compile({QStringLiteral("? ?? ?"), Mode::Hex}, &error));
        QVERIFY(!SearchPattern::compile({QStringLiteral("4 8B"), Mode::Hex}, &error));
        QVERIFY(error.contains(QLatin1String("48 8B ?? ?? E8")));
        // A wildcard matches a line break too.
        QCOMPARE(matches(text("xA\nBy"), compile("41 ?? 42", Mode::Hex)), QStringList{"1:3@0"});
        QCOMPARE(matches(text("xA\nBy"), compile("41 0? 42", Mode::Hex)), QStringList{"1:3@0"});
        // Half bytes against the obvious search.
        const QStringList halves = matches(r, compile("4? ? 4?", Mode::Hex));
        int expected = 0;
        for (qsizetype i = 0; i + 2 < random.size();) { // matches do not overlap
            const bool hit = (quint8(random[i]) >> 4) == 4 && (quint8(random[i + 2]) >> 4) == 4;
            expected += hit ? 1 : 0;
            i += hit ? 3 : 1;
        }
        QCOMPARE(halves.size(), expected);
    }

    void invalidExtendedEscapesAreReported()
    {
        QString error;
        QVERIFY(!SearchPattern::compile({"\\q", Mode::Extended}, &error));
        QVERIFY(error.contains("\\q"));
        QVERIFY(!SearchPattern::compile({"\\x4", Mode::Extended}, &error));
        QVERIFY(!SearchPattern::compile({"end\\", Mode::Extended}, &error));
    }

    void regexMatchesPerLine()
    {
        const PieceTable t = text("id=1\nid=22\nname=x\n");
        QCOMPARE(matches(t, compile("^id=(\\d+)$", Mode::Regex)), (QStringList{"0:4@0", "5:5@1"}));
        QString error;
        QVERIFY(!SearchPattern::compile({"(unclosed", Mode::Regex}, &error));
        QVERIFY(error.contains("regular expression"));
    }

    void regexOffsetsAreBytesEvenWithUmlauts()
    {
        const PieceTable t = text("äöü key=\xC3\xA4");
        QCOMPARE(matches(t, compile("key=.", Mode::Regex)), QStringList{"7:6@0"});
    }

    void replacementTemplates()
    {
        const SearchPattern regex = compile("(\\w+)=(\\w+)", Mode::Regex);
        QCOMPARE(regex.replacement("$2=$1", {"a=b", "a", "b"}), QByteArray("b=a"));
        QCOMPARE(regex.replacement("\\2:\\1\\n", {"a=b", "a", "b"}), QByteArray("b:a\n"));
        QCOMPARE(regex.replacement("${1}0", {"a=b", "a", "b"}), QByteArray("a0"));
        QCOMPARE(compile("x", Mode::Normal).replacement("$1\\n", {}), QByteArray("$1\\n"));
        QCOMPARE(compile("x", Mode::Extended).replacement("a\\tb", {}), QByteArray("a\tb"));
    }

    void rangeLimitsAndMidLineStart()
    {
        const PieceTable t = text("x x x x");
        QCOMPARE(matches(t, compile("x"), 3, 6), (QStringList{"4:1@0"}));
        // ^ still means the start of the line when the range starts in the middle of it.
        QCOMPARE(matches(t, compile("^x", Mode::Regex), 1), QStringList{});
    }

    void findNextForwardBackwardAndWrap()
    {
        const PieceTable t = text("one two one two one");
        const SearchPattern one = compile("one");
        bool wrapped = false;
        QCOMPARE(TextSearch::findNext(t, one, 1, true, false)->offset, 8);
        QCOMPARE(TextSearch::findNext(t, one, 16, true, false)->offset, 16); // a match at `from` counts
        QVERIFY(!TextSearch::findNext(t, one, 17, true, false));
        QCOMPARE(TextSearch::findNext(t, one, 17, true, true, &wrapped)->offset, 0);
        QVERIFY(wrapped);
        QCOMPARE(TextSearch::findNext(t, one, 16, false, false)->offset, 8);
        QCOMPARE(TextSearch::findNext(t, one, 0, false, true, &wrapped)->offset, 16);
        QVERIFY(wrapped);
    }

    void matchesAcrossChunkBordersAreFound()
    {
        // The engine reads 4 MiB chunks; put a match right across the border
        // (in a normal line: lines longer than 4 MiB are searched in pieces).
        QByteArray data(4 * 1024 * 1024 - 100, 'a');
        data += '\n';
        data += QByteArray(97, 'a');
        data += "XYZ"; // starts 2 bytes before the 4 MiB border
        data += QByteArray(10, '\n');
        data += "XYZ";
        const PieceTable t = text(data);
        QCOMPARE(matches(t, compile("XYZ")).size(), 2);
        QCOMPARE(matches(t, compile("Z\\n\\n", Mode::Extended)).size(), 1);
    }

    void searchJobFindsFilesWithFilters()
    {
        QTemporaryDir root;
        test::writeFile(root, "a.txt", "needle\nhay\nneedle");
        test::writeFile(root, "b.json", "{\"needle\": 1}");
        test::writeFile(root, "c.log", "needle");
        QDir(root.path()).mkdir("sub");
        test::writeFile(root, "sub/d.txt", "no match here\nneedle");
        test::writeFile(root, "sub/e.txt", QByteArray("needle\0binary", 13));

        SearchJob job;
        QList<SearchResult> results;
        connect(&job, &SearchJob::resultsFound, this, [&](const QList<SearchResult> &batch) { results += batch; });
        QSignalSpy finished(&job, &SearchJob::finished);
        job.searchFiles({root.path(), "*.txt;*.json", true, true, {}}, compile("needle").query());
        QVERIFY(finished.wait(10000));

        QCOMPARE(results.size(), 4); // a.txt x2, b.json, sub/d.txt; not c.log, not the binary file
        QCOMPARE(finished.first().at(0).toInt(), 4);
        QCOMPARE(finished.first().at(1).toInt(), 3);
        const auto d = std::find_if(results.begin(), results.end(),
                                    [](const SearchResult &r) { return r.source.endsWith("d.txt"); });
        QVERIFY(d != results.end());
        QCOMPARE(d->line, 1);
        QCOMPARE(d->lineText, QStringLiteral("needle"));
        QCOMPARE(d->matchStart, 0);
        QCOMPARE(d->matchLength, 6);
    }

    // Folders by name (wildcards) are not entered; large files are skipped (preferences, 2026-11-14).
    void searchJobSkipsFoldersAndLargeFiles()
    {
        QTemporaryDir root;
        test::writeFile(root, "a.txt", "needle");
        QDir(root.path()).mkpath("node_modules/deep");
        test::writeFile(root, "node_modules/deep/x.txt", "needle");
        QDir(root.path()).mkpath("build-debug");
        test::writeFile(root, "build-debug/y.txt", "needle");
        QDir(root.path()).mkpath("src");
        test::writeFile(root, "src/z.txt", "needle");
        test::writeFile(root, "src/big.txt", QByteArray("needle") + QByteArray(2 * 1024 * 1024, 'x'));

        SearchJob job;
        QStringList found;
        connect(&job, &SearchJob::resultsFound, this, [&](const QList<SearchResult> &batch) {
            for (const SearchResult &r : batch)
                found << QDir(root.path()).relativeFilePath(r.source);
        });
        QSignalSpy finished(&job, &SearchJob::finished);
        SearchJob::FileOptions options{root.path(), "*.txt", true, true, {}};
        options.skipFolders = SearchJob::splitList(QStringLiteral(" node_modules ; build* "));
        options.maxFileSize = 1024 * 1024;
        job.searchFiles(options, compile("needle").query());
        QVERIFY(finished.wait(10000));
        found.sort();
        QCOMPARE(found, (QStringList{"a.txt", "src/z.txt"}));
        QCOMPARE(SearchJob::splitList(QStringLiteral("a;;b , c")), (QStringList{"a", "b", "c"}));
    }

    void searchJobOnASnapshotAndCancel()
    {
        Document document;
        document.insert(0, "find me\nand me");
        SearchJob job;
        QList<SearchResult> results;
        connect(&job, &SearchJob::resultsFound, this, [&](const QList<SearchResult> &batch) { results += batch; });
        QSignalSpy finished(&job, &SearchJob::finished);
        job.searchText(document.snapshot(), "doc", 42, compile("me"));
        document.insert(0, "edits after the snapshot do not matter "); // the job searches the snapshot
        QVERIFY(finished.wait(10000));
        QCOMPARE(results.size(), 2);
        QCOMPARE(results.at(1).tag, quintptr(42));
        QCOMPARE(results.at(1).offset, 12);

        job.searchText(document.snapshot(), "doc", 42, compile("me"));
        job.cancel(); // no results or finished signal from a cancelled search
        QVERIFY(!job.isRunning());
    }

    void compoundEditIsOneUndoStep()
    {
        Document document;
        document.insert(0, "a a a");
        document.breakUndoGroup();
        document.beginCompoundEdit();
        document.replace(4, 1, "b");
        document.replace(2, 1, "b");
        document.replace(0, 1, "b");
        document.endCompoundEdit();
        QCOMPARE(document.read(0, document.size()), QByteArray("b b b"));
        document.undo();
        QCOMPARE(document.read(0, document.size()), QByteArray("a a a"));
    }
};

QTEST_GUILESS_MAIN(TestSearch)
#include "tst_search.moc"
