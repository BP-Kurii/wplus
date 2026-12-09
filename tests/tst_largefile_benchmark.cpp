// Opens a generated log file of WPLUS_BENCH_MB megabytes and reports how long
// it takes until the first lines are readable and until indexing is done.
// Skipped unless WPLUS_BENCH_MB is set, e.g. WPLUS_BENCH_MB=2048.

#include "TestUtil.h"
#include "core/Document.h"

#include <QSignalSpy>
#include <QtTest>

using namespace wplus;

class LargeFileBenchmark : public QObject
{
    Q_OBJECT

private slots:
    void openHugeFile()
    {
        const qint64 megabytes = qEnvironmentVariableIntValue("WPLUS_BENCH_MB");
        if (megabytes <= 0)
            QSKIP("set WPLUS_BENCH_MB to run this benchmark");

        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("huge.log"));
        {
            QFile out(path);
            QVERIFY(out.open(QIODevice::WriteOnly));
            QByteArray block;
            for (int i = 0; block.size() < 1024 * 1024; ++i)
                block.append("2026-11-09 12:00:00.000 ERROR [worker-" + QByteArray::number(i % 16)
                             + "] Connection refused while calling the service\n");
            for (qint64 i = 0; i < megabytes; ++i)
                QCOMPARE(out.write(block), block.size());
        }

        Document document;
        QSignalSpy finished(&document, &Document::indexingFinished);
        QElapsedTimer timer;
        timer.start();
        QVERIFY(document.load(path));
        const QByteArray firstScreen = document.read(document.lineStart(0), 8 * 1024);
        const qint64 firstScreenMs = timer.elapsed();
        QVERIFY(!firstScreen.isEmpty());

        QVERIFY(finished.wait(30 * 60 * 1000));
        qInfo("%lld MB: first screen after %lld ms, %lld lines indexed after %lld ms", megabytes,
              firstScreenMs, document.lineCount(), timer.elapsed());
        QVERIFY2(firstScreenMs < 500, "the first screen must appear immediately");
    }
};

QTEST_GUILESS_MAIN(LargeFileBenchmark)
#include "tst_largefile_benchmark.moc"
