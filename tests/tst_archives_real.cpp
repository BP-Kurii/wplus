// Real installers that are not ours to publish: every *.exe directly in assets-test
// (git-ignored, see .gitignore) is listed and unpacked as the Archive Contents plugin does it,
// read from disk in pieces. Without such files the test is skipped. Label "slow".
#include "TestUtil.h"
#include "plugins/archives/ArchiveData.h"
#include "plugins/archives/ArchiveList.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QMutex>
#include <QtTest>

using namespace wplus::archives;

namespace {

// Reads the file in pieces; the reader may be called from several threads.
class FileReader
{
public:
    explicit FileReader(const QString &path) : m_file(path) { m_ok = m_file.open(QIODevice::ReadOnly); }
    bool isOpen() const { return m_ok; }
    qint64 size() const { return m_file.size(); }
    QByteArray read(qint64 offset, qint64 length)
    {
        QMutexLocker lock(&m_mutex);
        if (!m_file.seek(offset))
            return {};
        return m_file.read(length);
    }

private:
    QFile m_file;
    QMutex m_mutex;
    bool m_ok = false;
};

QStringList realInstallers()
{
    const QDir dir(QStringLiteral(WPLUS_TEST_ASSETS_DIR));
    QStringList result;
    for (const QString &name : dir.entryList({QStringLiteral("*.exe")}, QDir::Files, QDir::Name))
        result << dir.filePath(name);
    return result;
}

} // namespace

class TestArchivesReal : public QObject
{
    Q_OBJECT

private slots:
    void installers_data()
    {
        QTest::addColumn<QString>("path");
        const QStringList files = realInstallers();
        if (files.isEmpty())
            QSKIP("no real installers in assets-test (*.exe, git-ignored)");
        for (const QString &path : files)
            QTest::newRow(qPrintable(QFileInfo(path).fileName())) << path;
    }

    // Listed from the installer's script and every file unpacked without an error.
    void installers()
    {
        QFETCH(QString, path);
        FileReader file(path);
        QVERIFY(file.isOpen());
        const qint64 size = file.size();
        const Reader read = [&file](qint64 offset, qint64 length) { return file.read(offset, length); };
        const QByteArray head = read(0, kDetectionHead);
        const qint64 tailSize = std::min<qint64>(size, 65557);
        const QByteArray tail = read(size - tailSize, tailSize);
        ArchiveKind kind = detectArchive(head, tail);
        if (kind == ArchiveKind::None && mayHoldArchives(head))
            kind = ArchiveKind::Program;
        QCOMPARE(kind, ArchiveKind::Program);

        const std::atomic_bool cancelled{false};
        QElapsedTimer timer;
        timer.start();
        const ArchiveListing listing = listArchive(kind, path, size, read, cancelled);
        const qint64 listed = timer.elapsed();
        QVERIFY2(listing.error.isEmpty(), qPrintable(listing.error));
        QVERIFY(listing.kind == ArchiveKind::NsisBi || listing.kind == ArchiveKind::Nsis);
        QVERIFY(!listing.entries.empty());

        qint64 total = 0;
        std::vector<int> files;
        for (int i = 0; i < int(listing.entries.size()); ++i) {
            const ArchiveEntry &entry = listing.entries[size_t(i)];
            if (entry.directory)
                continue;
            QVERIFY2(entry.data >= 0, qPrintable(entry.path));
            QVERIFY2(listing.data[size_t(entry.data)].unsupported.isEmpty(), qPrintable(entry.path));
            total += std::max<qint64>(entry.size, 0);
            files.push_back(i);
        }
        qInfo("%s: %s, %d files, %lld bytes unpacked, listed in %lld ms", qPrintable(QFileInfo(path).fileName()),
              qPrintable(kindName(listing.kind)), int(files.size()), total, listed);

        // Unpack everything, only counting: each file's length must match the listing.
        timer.restart();
        QHash<int, qint64> written;
        QStringList errors;
        unpackEntries(
            listing, files, read, size,
            [&](int entry) -> Sink {
                written[entry] = 0;
                return [&written, entry](const char *, qint64 length) {
                    written[entry] += length;
                    return true;
                };
            },
            [&](int entry, const QString &error) {
                if (!error.isEmpty())
                    errors << listing.entries[size_t(entry)].path + QStringLiteral(": ") + error;
            },
            cancelled);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.mid(0, 10).join('\n')));
        for (int entry : files) {
            const ArchiveEntry &e = listing.entries[size_t(entry)];
            if (e.size >= 0)
                QVERIFY2(written.value(entry) == e.size, qPrintable(e.path));
        }
        qInfo("unpacked in %lld ms", timer.elapsed());
    }
};

QTEST_GUILESS_MAIN(TestArchivesReal)
#include "tst_archives_real.moc"
