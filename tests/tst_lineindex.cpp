#include "TestUtil.h"
#include "core/LineIndex.h"

#include <QtTest>

using namespace wplus;

class TestLineIndex : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_files = 0;

    PieceTable table(const QByteArray &content)
    {
        if (content.isEmpty())
            return PieceTable();
        return PieceTable(FileSource::open(test::writeFile(m_dir, QStringLiteral("f%1.txt").arg(m_files++), content)));
    }

    static LineIndex build(const PieceTable &text, qint64 interval)
    {
        LineIndex index(interval);
        const QByteArray data = text.read(0, text.size());
        qint64 newlines = 0;
        std::vector<LineIndex::Checkpoint> checkpoints;
        LineIndex::scan(data.constData(), data.size(), 0, interval, newlines, checkpoints);
        index.appendCheckpoints(checkpoints, newlines, true);
        return index;
    }

    static void verify(const LineIndex &index, const PieceTable &text)
    {
        const QByteArray data = text.read(0, text.size());
        const std::vector<qint64> expected = test::naiveLineStarts(data);
        QCOMPARE(index.lineCount(), qint64(expected.size()));
        QCOMPARE(index.lineStarts(text, 0, qint64(expected.size()) + 5), expected);
        for (qint64 first = 0; first < qint64(expected.size()); first += 7) {
            const auto starts = index.lineStarts(text, first, 3);
            const std::vector<qint64> slice(expected.begin() + first,
                                            expected.begin() + std::min<qint64>(first + 3, expected.size()));
            QCOMPARE(starts, slice);
        }
        for (qint64 offset = 0; offset <= data.size(); offset += 13) {
            const auto it = std::upper_bound(expected.begin(), expected.end(), offset);
            QCOMPARE(index.lineOf(text, offset), qint64(it - expected.begin()) - 1);
        }
    }

private slots:
    void emptyDocumentHasOneLine()
    {
        const PieceTable text;
        const LineIndex index = build(text, 4);
        QCOMPARE(index.lineCount(), 1);
        QCOMPARE(index.lineStarts(text, 0, 5), std::vector<qint64>{0});
        QCOMPARE(index.lineOf(text, 0), 0);
    }

    void lineStartsMatchNaiveScan_data()
    {
        QTest::addColumn<QByteArray>("content");
        QTest::newRow("lf") << QByteArray("a\nb\nc");
        QTest::newRow("crlf") << QByteArray("a\r\nb\r\n");
        QTest::newRow("only newlines") << QByteArray("\n\n\n");
        QTest::newRow("no newline") << QByteArray("no newline");
        QRandomGenerator rng(7);
        QTest::newRow("random") << test::randomBytes(rng, 30000);
    }

    void lineStartsMatchNaiveScan()
    {
        QFETCH(QByteArray, content);
        const PieceTable text = table(content);
        for (qint64 interval : {1, 4, 1024})
            verify(build(text, interval), text);
    }

    void incrementalBuildMatchesFullScan()
    {
        QRandomGenerator rng(11);
        const QByteArray content = test::randomBytes(rng, 50000);
        const PieceTable text = table(content);

        LineIndex index(4);
        index.beginIncremental();
        qint64 newlines = 0;
        for (qint64 position = 0; position < content.size();) {
            const qint64 length = std::min<qint64>(1 + rng.bounded(5000), content.size() - position);
            std::vector<LineIndex::Checkpoint> batch;
            LineIndex::scan(content.constData() + position, length, position, 4, newlines, batch);
            position += length;
            index.appendCheckpoints(batch, newlines, position == content.size());
        }
        verify(index, text);
    }

    void incompleteIndexKnowsWhereTheNextLineStarts()
    {
        const PieceTable text = table("one\ntwo\nthree\nfour");
        LineIndex index(4);
        index.beginIncremental();
        index.appendCheckpoints({}, 2, false); // "one\n" and "two\n" are known
        QCOMPARE(index.lineCount(), 2);
        QCOMPARE(index.lineStarts(text, 1, 2), (std::vector<qint64>{4, 8}));
    }

    void editsKeepTheIndexConsistent()
    {
        QRandomGenerator rng(3);
        PieceTable text = table(test::randomBytes(rng, 20000));
        LineIndex index = build(text, 4);

        for (int i = 0; i < 1500; ++i) {
            const qint64 position = rng.bounded(int(text.size()) + 1);
            const qint64 line = index.lineOf(text, position);
            if (rng.bounded(2) == 0) {
                // Sometimes paste a big block, so checkpoints inside inserted text are tested too.
                const QByteArray bytes = test::randomBytes(rng, rng.bounded(10) == 0 ? 2000 : 1 + rng.bounded(30));
                text.insert(position, {text.appendBytes(bytes)});
                index.onInsert(position, line, bytes);
            } else {
                const qint64 length = std::min<qint64>(rng.bounded(80), text.size() - position);
                const QByteArray removed = text.read(position, length);
                text.remove(position, length);
                index.onRemove(position, length, removed.count('\n'));
            }
            if (i % 100 == 0)
                verify(index, text);
        }
        verify(index, text);
    }
};

QTEST_GUILESS_MAIN(TestLineIndex)
#include "tst_lineindex.moc"
