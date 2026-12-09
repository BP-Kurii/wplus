// The diff engine: line blocks, options, word differences inside lines,
// optimal scripts for small inputs, large inputs with anchors, cancelling.

#include "core/TextDiff.h"

#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QtTest>

using namespace wplus;
using Kind = DiffBlock::Kind;

namespace {

QByteArray lines(const QStringList &list)
{
    return list.join(QLatin1Char('\n')).toUtf8();
}

// Applies an edit script: equal spans must hold equal values and the spans must cover both.
bool valid(const std::vector<quint64> &a, const std::vector<quint64> &b, const std::vector<TextDiff::Span> &spans)
{
    qsizetype x = 0;
    qsizetype y = 0;
    for (const TextDiff::Span &s : spans) {
        if (s.aStart != x || s.bStart != y)
            return false;
        if (s.equal) {
            if (s.aCount != s.bCount)
                return false;
            for (qsizetype i = 0; i < s.aCount; ++i)
                if (a[size_t(x + i)] != b[size_t(y + i)])
                    return false;
        }
        x += s.aCount;
        y += s.bCount;
    }
    return x == qsizetype(a.size()) && y == qsizetype(b.size());
}

qsizetype lcs(const std::vector<quint64> &a, const std::vector<quint64> &b)
{
    std::vector<std::vector<qsizetype>> t(a.size() + 1, std::vector<qsizetype>(b.size() + 1, 0));
    for (size_t i = 1; i <= a.size(); ++i)
        for (size_t j = 1; j <= b.size(); ++j)
            t[i][j] = a[i - 1] == b[j - 1] ? t[i - 1][j - 1] + 1 : std::max(t[i - 1][j], t[i][j - 1]);
    return t[a.size()][b.size()];
}

qsizetype equalCount(const std::vector<TextDiff::Span> &spans)
{
    qsizetype n = 0;
    for (const auto &s : spans)
        n += s.equal ? s.aCount : 0;
    return n;
}

} // namespace

class TestTextDiff : public QObject
{
    Q_OBJECT

private slots:
    void blocks()
    {
        DiffResult same = TextDiff::compare("a\nb\n", "a\nb\n");
        QVERIFY(same.complete);
        QVERIFY(same.identical());
        QCOMPARE(same.leftLines, 3); // like Document::lineCount(): the empty last line counts
        QCOMPARE(same.blocks.size(), size_t(1));

        const DiffResult r = TextDiff::compare(lines({"one", "two", "three", "four"}), lines({"one", "2", "three", "four", "five"}));
        QCOMPARE(r.differenceCount(), 2);
        QCOMPARE(r.blocks.size(), size_t(4));
        QCOMPARE(r.blocks[0], (DiffBlock{Kind::Equal, 0, 1, 0, 1}));
        QCOMPARE(r.blocks[1], (DiffBlock{Kind::Changed, 1, 1, 1, 1}));
        QCOMPARE(r.blocks[2], (DiffBlock{Kind::Equal, 2, 2, 2, 2}));
        QCOMPARE(r.blocks[3], (DiffBlock{Kind::Inserted, 4, 0, 4, 1}));

        const DiffResult deleted = TextDiff::compare(lines({"a", "b", "c"}), lines({"a", "c"}));
        QCOMPARE(deleted.blocks[1], (DiffBlock{Kind::Deleted, 1, 1, 1, 0}));

        const DiffResult empty = TextDiff::compare("", "x\ny");
        QCOMPARE(empty.leftLines, 1);
        QCOMPARE(empty.rightLines, 2);
        QCOMPARE(empty.blocks.size(), size_t(1));
        QCOMPARE(empty.blocks[0].kind, Kind::Changed);
    }

    void options()
    {
        QVERIFY(TextDiff::compare("a\r\nb\r\n", "a\nb\n").identical()); // line endings ignored by default
        DiffOptions strict;
        strict.ignoreLineEndings = false;
        QCOMPARE(TextDiff::compare("a\r\nb\r\n", "a\nb\n", strict).differenceCount(), 1);

        const QByteArray left = "int  x =\t1;  \n  y();\n";
        const QByteArray right = "int x = 1;\ny();\n";
        QCOMPARE(TextDiff::compare(left, right).differenceCount(), 1);
        DiffOptions changes;
        changes.whitespace = DiffOptions::Whitespace::IgnoreChanges;
        QVERIFY(TextDiff::compare(left, right, changes).identical());
        QVERIFY(!TextDiff::compare("ab\n", "a b\n", changes).identical()); // a space inside a word still counts
        DiffOptions all;
        all.whitespace = DiffOptions::Whitespace::IgnoreAll;
        QVERIFY(TextDiff::compare("ab\n", "a b\n", all).identical());

        DiffOptions caseless;
        caseless.ignoreCase = true;
        QVERIFY(TextDiff::compare("Hello World\n", "hello world\n", caseless).identical());
        QVERIFY(!TextDiff::compare("Hello\n", "hello\n").identical());
    }

    void optimalForSmallInputs()
    {
        QRandomGenerator random(4711);
        for (int round = 0; round < 400; ++round) {
            std::vector<quint64> a(size_t(random.bounded(0, 25)));
            std::vector<quint64> b(size_t(random.bounded(0, 25)));
            const int alphabet = random.bounded(2, 6);
            for (auto &v : a)
                v = random.bounded(alphabet);
            for (auto &v : b)
                v = random.bounded(alphabet);
            bool approximate = true;
            const auto spans = TextDiff::diffSequences(a, b, &approximate);
            QVERIFY2(valid(a, b, spans), qPrintable(QString::number(round)));
            QVERIFY(!approximate);
            QCOMPARE(equalCount(spans), lcs(a, b)); // as few edits as possible
        }
    }

    void largeInputsUseAnchors()
    {
        // 200,000 lines with a few changes: fast, and exactly the changed lines are reported.
        QByteArray left;
        QByteArray right;
        for (int i = 0; i < 200000; ++i) {
            const QByteArray line = "line " + QByteArray::number(i) + " of the log\n";
            left += line;
            if (i == 1000)
                right += "inserted line\n";
            if (i == 50000)
                continue; // deleted
            right += i == 120000 ? QByteArray("changed line\n") : line;
        }
        QElapsedTimer timer;
        timer.start();
        const DiffResult r = TextDiff::compare(left, right);
        QVERIFY(r.complete);
        QVERIFY2(timer.elapsed() < 20000, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(r.differenceCount(), 3);
        std::vector<DiffBlock> differences;
        for (const DiffBlock &b : r.blocks)
            if (b.kind != Kind::Equal)
                differences.push_back(b);
        QCOMPARE(differences[0], (DiffBlock{Kind::Inserted, 1000, 0, 1000, 1}));
        QCOMPARE(differences[1], (DiffBlock{Kind::Deleted, 50000, 1, 50001, 0}));
        QCOMPARE(differences[2], (DiffBlock{Kind::Changed, 120000, 1, 120000, 1}));

        // Mapping lines through the blocks.
        QCOMPARE(r.mapLine(999, true), 999);
        QCOMPARE(r.mapLine(1000, true), 1001);
        QCOMPARE(r.mapLine(1000, false), 1000); // the inserted line: where it would be on the left
        QCOMPARE(r.mapLine(60000, true), 60000);
        QCOMPARE(r.mapLine(120000, true), 120000);
        QCOMPARE(r.blockAt(120000, true), r.blockAt(120000, false));
        QCOMPARE(r.blocks[size_t(r.blockAt(50000, true))].kind, Kind::Deleted);
    }

    void veryDifferentInputsStayFast()
    {
        // No unique lines and many differences: it must not take long; the result is valid.
        std::vector<quint64> a(30000);
        std::vector<quint64> b(30000);
        QRandomGenerator random(1);
        for (auto &v : a)
            v = random.bounded(3);
        for (auto &v : b)
            v = random.bounded(3);
        QElapsedTimer timer;
        timer.start();
        bool approximate = false;
        const auto spans = TextDiff::diffSequences(a, b, &approximate);
        QVERIFY(valid(a, b, spans));
        QVERIFY2(timer.elapsed() < 20000, qPrintable(QString::number(timer.elapsed())));
    }

    void cancelling()
    {
        QByteArray big;
        for (int i = 0; i < 100000; ++i)
            big += "x" + QByteArray::number(i % 7) + "\n";
        const PieceTable left = PieceTable::fromBytes(big);
        const PieceTable right = PieceTable::fromBytes(big + "end\n");
        std::stop_source stop;
        stop.request_stop();
        QVERIFY(!TextDiff::compare(left, right, {}, stop.get_token()).complete);
        int last = -1;
        QVERIFY(TextDiff::compare(left, right, {}, {}, [&](int percent) { last = percent; }).complete);
        QCOMPARE(last, 100);
    }

    void wordsInsideLines()
    {
        const auto d = TextDiff::compareLine("the quick brown fox", "the quick red fox");
        QCOMPARE(d.left.size(), size_t(1));
        QCOMPARE(d.left[0], (std::pair<qsizetype, qsizetype>(10, 15))); // "brown"
        QCOMPARE(d.right[0], (std::pair<qsizetype, qsizetype>(10, 13))); // "red"

        const auto utf8 = TextDiff::compareLine("Größe: 10", "Grösse: 10"); // a whole word, not half a character
        QCOMPARE(utf8.left[0], (std::pair<qsizetype, qsizetype>(0, 7))); // ö and ß take two bytes
        QCOMPARE(utf8.right[0], (std::pair<qsizetype, qsizetype>(0, 7)));

        const auto added = TextDiff::compareLine("a = 1;", "a = 1; // note");
        QVERIFY(added.left.empty());
        QCOMPARE(added.right[0], (std::pair<qsizetype, qsizetype>(6, 14)));

        DiffOptions caseless;
        caseless.ignoreCase = true;
        QVERIFY(TextDiff::compareLine("Hello World", "hello WORLD", caseless).left.empty());
        QVERIFY(TextDiff::compareLine("x\r", "x").right.empty()); // the CR of the line ending
    }
};

QTEST_GUILESS_MAIN(TestTextDiff)
#include "tst_textdiff.moc"
