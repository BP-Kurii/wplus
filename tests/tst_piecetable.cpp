#include "TestUtil.h"
#include "core/PieceTable.h"

#include <QtTest>

using namespace wplus;

class TestPieceTable : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_files = 0;

    std::shared_ptr<FileSource> source(const QByteArray &content)
    {
        return FileSource::open(test::writeFile(m_dir, QStringLiteral("f%1.bin").arg(m_files++), content));
    }
    static void insertBytes(PieceTable &table, qint64 position, const QByteArray &bytes)
    {
        table.insert(position, {table.appendBytes(bytes)});
    }
    static QByteArray all(const PieceTable &table) { return table.read(0, table.size()); }

private slots:
    void emptyTable()
    {
        PieceTable table;
        QCOMPARE(table.size(), 0);
        QCOMPARE(table.read(0, 10), QByteArray());
    }

    void insertIntoEmptyTable()
    {
        PieceTable table;
        insertBytes(table, 0, "world");
        insertBytes(table, 0, "hello ");
        insertBytes(table, 11, "!");
        QCOMPARE(all(table), QByteArray("hello world!"));
    }

    void originalFileIsReadOnDemand()
    {
        PieceTable table(source("Hello World"));
        QCOMPARE(table.size(), 11);
        insertBytes(table, 5, ",");
        QCOMPARE(all(table), QByteArray("Hello, World"));
        QCOMPARE(table.read(4, 4), QByteArray("o, W"));
    }

    void consecutiveTypingExtendsOnePiece()
    {
        PieceTable table(source("ab"));
        insertBytes(table, 1, "x");
        insertBytes(table, 2, "y");
        insertBytes(table, 3, "z");
        QCOMPARE(all(table), QByteArray("axyzb"));
        QCOMPARE(table.pieces().size(), size_t(3));
    }

    void removedPiecesCanBeReinserted()
    {
        PieceTable table(source("0123456789"));
        insertBytes(table, 5, "abc");
        const Pieces removed = table.remove(3, 6);
        QCOMPARE(table.bytesOf(removed), QByteArray("34abc5"));
        QCOMPARE(all(table), QByteArray("0126789"));
        table.insert(3, removed);
        QCOMPARE(all(table), QByteArray("01234abc56789"));
    }

    void materializedPiecesSurviveClosingTheOriginal()
    {
        auto original = source("Hello World");
        PieceTable table(original);
        const Pieces removed = table.remove(0, 6);
        const Pieces copy = table.materialized(removed);
        original->close();
        QCOMPARE(table.bytesOf(copy), QByteArray("Hello "));
    }

    void randomEditsMatchReference()
    {
        QRandomGenerator rng(42);
        QByteArray reference = test::randomBytes(rng, 20000);
        PieceTable table(source(reference));

        for (int i = 0; i < 3000; ++i) {
            const qint64 position = rng.bounded(int(reference.size()) + 1);
            switch (rng.bounded(3)) {
            case 0: {
                const QByteArray bytes = test::randomBytes(rng, 1 + rng.bounded(20));
                insertBytes(table, position, bytes);
                reference.insert(position, bytes);
                break;
            }
            case 1: {
                const qint64 length = std::min<qint64>(rng.bounded(50), reference.size() - position);
                table.remove(position, length);
                reference.remove(position, length);
                break;
            }
            default: { // remove and put back, like undo does
                const qint64 length = std::min<qint64>(rng.bounded(50), reference.size() - position);
                table.insert(position, table.remove(position, length));
                break;
            }
            }
            QCOMPARE(table.size(), reference.size());
            const qint64 from = rng.bounded(int(reference.size()) + 1);
            QCOMPARE(table.read(from, 100), reference.mid(from, 100));
        }
        QCOMPARE(all(table), reference);
    }
};

QTEST_GUILESS_MAIN(TestPieceTable)
#include "tst_piecetable.moc"
