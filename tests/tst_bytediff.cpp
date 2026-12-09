// Binary comparison: same offsets, aligned with inserted/removed bytes, moved blocks,
// large files with few changes, mapping offsets, cancelling.

#include "core/ByteDiff.h"

#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QtTest>

using namespace wplus;
using Kind = ByteDiffBlock::Kind;

namespace {

QByteArray randomBytes(qsizetype size, quint32 seed)
{
    QRandomGenerator random(seed);
    QByteArray bytes(size, Qt::Uninitialized);
    for (qsizetype i = 0; i < size; ++i)
        bytes[i] = char(random.bounded(256));
    return bytes;
}

// The blocks cover both sides without gaps, equal blocks hold equal bytes.
bool consistent(const ByteDiffResult &result, const QByteArray &left, const QByteArray &right)
{
    qint64 a = 0;
    qint64 b = 0;
    for (const ByteDiffBlock &block : result.blocks) {
        if (block.leftStart != a || block.rightStart != b)
            return false;
        if (block.kind == Kind::Equal
            && (block.leftLength != block.rightLength || left.mid(a, block.leftLength) != right.mid(b, block.rightLength)))
            return false;
        a += block.leftLength;
        b += block.rightLength;
    }
    return a == left.size() && b == right.size();
}

std::vector<ByteDiffBlock> differences(const ByteDiffResult &result)
{
    std::vector<ByteDiffBlock> out;
    for (const ByteDiffBlock &block : result.blocks)
        if (block.kind != Kind::Equal)
            out.push_back(block);
    return out;
}

} // namespace

class TestByteDiff : public QObject
{
    Q_OBJECT

private slots:
    void identicalFiles()
    {
        const QByteArray data = randomBytes(300000, 1);
        for (const bool align : {true, false}) {
            ByteDiffOptions options;
            options.align = align;
            const ByteDiffResult result = ByteDiff::compare(data, data, options);
            QVERIFY(result.complete);
            QVERIFY(result.identical());
            QCOMPARE(result.blocks.size(), size_t(1));
        }
        QVERIFY(ByteDiff::compare(QByteArray(), QByteArray()).identical());
    }

    void sameOffsetsMarkChangedBytes()
    {
        QByteArray left = QByteArray("ABCDEFGHIJKLMNOP");
        QByteArray right = left;
        right[3] = 'x';
        right[4] = 'y';
        right[10] = 'z';
        right += "TAIL";
        ByteDiffOptions options;
        options.align = false;
        const ByteDiffResult result = ByteDiff::compare(left, right, options);
        QVERIFY(consistent(result, left, right));
        const auto diffs = differences(result);
        QCOMPARE(diffs.size(), size_t(3));
        QCOMPARE(diffs[0], (ByteDiffBlock{Kind::Changed, 3, 2, 3, 2}));
        QCOMPARE(diffs[1], (ByteDiffBlock{Kind::Changed, 10, 1, 10, 1}));
        QCOMPARE(diffs[2], (ByteDiffBlock{Kind::Inserted, 16, 0, 16, 4}));
        QCOMPARE(result.differentBytes(), 7);
    }

    // One inserted byte: at the same offsets everything after it differs, aligned only the byte.
    void insertedBytesShiftNothing()
    {
        const QByteArray left = randomBytes(200000, 2);
        QByteArray right = left;
        right.insert(1000, "\x01\x02\x03", 3);
        right.remove(150000, 7);
        const ByteDiffResult result = ByteDiff::compare(left, right);
        QVERIFY(result.complete);
        QVERIFY(!result.approximate);
        QVERIFY(consistent(result, left, right));
        const auto diffs = differences(result);
        QCOMPARE(diffs.size(), size_t(2));
        QCOMPARE(diffs[0].kind, Kind::Inserted);
        QCOMPARE(diffs[0].leftStart, 1000);
        QCOMPARE(diffs[0].rightLength, 3);
        QCOMPARE(diffs[1].kind, Kind::Deleted);
        QCOMPARE(diffs[1].leftLength, 7);
        QCOMPARE(diffs[1].leftStart, 149997);

        ByteDiffOptions same;
        same.align = false;
        QVERIFY(ByteDiff::compare(left, right, same).differentBytes() > 100000);
    }

    // A block cut out and put in elsewhere is paired.
    void movedBlocksArePaired()
    {
        const QByteArray left = randomBytes(100000, 3);
        const QByteArray block = left.mid(20000, 500);
        QByteArray right = left;
        right.remove(20000, 500);
        right.insert(70000, block);
        const ByteDiffResult result = ByteDiff::compare(left, right);
        QVERIFY(consistent(result, left, right));
        const auto diffs = differences(result);
        QCOMPARE(diffs.size(), size_t(2));
        int deleted = -1;
        int inserted = -1;
        for (int k = 0; k < int(result.blocks.size()); ++k) {
            if (result.blocks[size_t(k)].kind == Kind::Deleted)
                deleted = k;
            if (result.blocks[size_t(k)].kind == Kind::Inserted)
                inserted = k;
        }
        QVERIFY(deleted >= 0 && inserted >= 0);
        QCOMPARE(result.blocks[size_t(deleted)].movedTo, inserted);
        QCOMPARE(result.blocks[size_t(inserted)].movedTo, deleted);
    }

    void changedBytesInsideAlignedFiles()
    {
        QByteArray left = randomBytes(5000, 4);
        QByteArray right = left;
        right[100] = char(~right[100]);
        right.insert(2000, "INSERTED");
        const ByteDiffResult result = ByteDiff::compare(left, right);
        QVERIFY(consistent(result, left, right));
        const auto diffs = differences(result);
        QCOMPARE(diffs.size(), size_t(2));
        QCOMPARE(diffs[0], (ByteDiffBlock{Kind::Changed, 100, 1, 100, 1}));
        QCOMPARE(diffs[1].kind, Kind::Inserted);
        QCOMPARE(diffs[1].rightLength, 8);
    }

    void mapOffsetsBetweenSides()
    {
        const QByteArray left = QByteArray("0123456789");
        const QByteArray right = QByteArray("01xx23456789");
        const ByteDiffResult result = ByteDiff::compare(left, right);
        QVERIFY(consistent(result, left, right));
        QCOMPARE(result.mapOffset(1, true), 1);
        QCOMPARE(result.mapOffset(2, true), 4);
        QCOMPARE(result.mapOffset(9, true), 11);
        QCOMPARE(result.mapOffset(2, false), 2); // inside the inserted bytes: where they go in on the left
        QCOMPARE(result.mapOffset(6, false), 4);
        QCOMPARE(result.blockAt(2, false), 1);
        QCOMPARE(result.blocks[1].kind, Kind::Inserted);
        QCOMPARE(result.blockAt(10, true), int(result.blocks.size()) - 1); // the end
    }

    // Different data is one approximate block, not a million single bytes.
    void unrelatedFilesStayFew()
    {
        const QByteArray left = randomBytes(400000, 5);
        const QByteArray right = randomBytes(380000, 6);
        QElapsedTimer timer;
        timer.start();
        const ByteDiffResult result = ByteDiff::compare(left, right);
        QVERIFY(result.complete);
        QVERIFY(consistent(result, left, right));
        QVERIFY2(result.differenceCount() < 1000, qPrintable(QString::number(result.differenceCount())));
        QVERIFY2(timer.elapsed() < 10000, qPrintable(QString::number(timer.elapsed())));
    }

    void maxDifferencesEndsWithOneBlock()
    {
        QByteArray left(10000, 'a');
        QByteArray right = left;
        for (int i = 0; i < 10000; i += 10)
            right[i] = 'b';
        ByteDiffOptions options;
        options.align = false;
        options.maxDifferences = 50;
        const ByteDiffResult result = ByteDiff::compare(left, right, options);
        QVERIFY(result.approximate);
        QVERIFY(consistent(result, left, right));
        QVERIFY(result.differenceCount() <= 51);
    }

    // 64 MiB with three small edits: prefix/suffix and chunks keep it quick.
    void largeFilesWithFewChanges()
    {
        const qint64 size = 64 << 20;
        QByteArray left = randomBytes(1 << 20, 7).repeated(64);
        QCOMPARE(left.size(), size);
        QByteArray right = left;
        right[5'000'000] = char(~right[5'000'000]);
        right.insert(30'000'000, "\xAA\xBB", 2);
        right.remove(60'000'000, 100);
        QElapsedTimer timer;
        timer.start();
        const ByteDiffResult result = ByteDiff::compare(left, right);
        QVERIFY(result.complete);
        QVERIFY(consistent(result, left, right));
        QCOMPARE(result.differenceCount(), 3);
        QCOMPARE(result.differentBytes(), 103);
        qInfo() << "64 MiB aligned:" << timer.elapsed() << "ms";
    }

    void cancelling()
    {
        const QByteArray data = randomBytes(1 << 20, 8);
        std::stop_source stop;
        stop.request_stop();
        const ByteDiff::Reader read = [&data](qint64 offset, qint64 length) { return data.mid(offset, length); };
        const ByteDiffResult result = ByteDiff::compare(read, data.size(), read, data.size(), {}, stop.get_token());
        QVERIFY(!result.complete);
    }
};

QTEST_GUILESS_MAIN(TestByteDiff)
#include "tst_bytediff.moc"
