// The Archive Contents plugin: archives recognized by their content, their file lists
// (ZIP, TAR, TAR.GZ/XZ/BZ2, GZIP, RAR 4/5, CAB, 7z, NSIS and the single compressed files), our
// own decoders (Deflate, LZMA, LZMA2, BZIP2, x86 filter), and the panel in the window.
#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/DocumentPage.h"
#include "app/MainWindow.h"
#include "app/PluginManager.h"
#include "plugins/archives/ArchiveData.h"
#include "plugins/archives/ArchiveExtract.h"
#include "plugins/archives/ArchiveInfo.h"
#include "plugins/archives/ArchiveList.h"
#include "plugins/archives/ArchivesPlugin.h"
#include "plugins/archives/ExternalTools.h"
#include "plugins/archives/Bzip2.h"
#include "plugins/archives/Inflate.h"
#include "plugins/archives/Lz4.h"
#include "plugins/archives/Ppmd.h"
#include "plugins/archives/Lzma.h"
#include "plugins/archives/Zstd.h"
#include "core/Document.h"
#include "editor/EditorView.h"
#include "editor/HexView.h"

#include <QAction>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QDialog>
#include <QLabel>
#include <QMenu>
#include <QMutex>
#include <QTreeView>
#include <QtTest>

using namespace wplus;
using namespace wplus::archives;

namespace {

QString asset(const QString &name)
{
    return QStringLiteral(WPLUS_TEST_ASSETS_DIR "/") + name;
}

// Windows Defender sometimes removes our NSIS samples as "Trojan:Win32/Wacatac.B!ml" (a guess of its
// machine learning): a missing sample is skipped with a warning instead of stopping
// the whole test.
bool nsisSampleMissing(const QString &name)
{
    if (QFileInfo::exists(asset(name)))
        return false;
    qWarning("%s is missing (removed by a virus scanner?), skipped", qPrintable(name));
    return true;
}

Reader readerOf(const QByteArray &bytes)
{
    return [bytes](qint64 offset, qint64 length) { return bytes.mid(qsizetype(offset), qsizetype(length)); };
}

ArchiveListing list(const QByteArray &bytes, const QString &fileName = {})
{
    const Reader read = [bytes](qint64 offset, qint64 length) { return bytes.mid(qsizetype(offset), qsizetype(length)); };
    const qint64 tail = std::min<qint64>(bytes.size(), 65557);
    const QByteArrayView head = QByteArrayView(bytes).first(std::min<qsizetype>(bytes.size(), kDetectionHead));
    ArchiveKind kind = detectArchive(head, QByteArrayView(bytes).last(qsizetype(tail)));
    if (kind == ArchiveKind::None && mayHoldArchives(head)) // as the plugin does: search the program
        kind = ArchiveKind::Program;
    const std::atomic_bool cancelled{false};
    return listArchive(kind, fileName, bytes.size(), read, cancelled);
}

ArchiveListing listFile(const QString &name)
{
    const QByteArray bytes = test::readFile(asset(name));
    if (bytes.isEmpty())
        qWarning("missing test file %s", qPrintable(name));
    return list(bytes, name);
}

const ArchiveEntry *find(const ArchiveListing &listing, const QString &path)
{
    for (const ArchiveEntry &entry : listing.entries)
        if (entry.path == path)
            return &entry;
    return nullptr;
}

QStringList paths(const ArchiveListing &listing)
{
    QStringList result;
    for (const ArchiveEntry &entry : listing.entries)
        result << entry.path;
    return result;
}

// What every file of an archive unpacks to (all at once, each packed stream once), and the
// errors of those that did not.
struct Unpacked
{
    ArchiveListing listing;
    QHash<QString, QByteArray> files;
    QHash<QString, QString> errors;
};

Unpacked unpackAll(const QString &name)
{
    Unpacked result;
    const QByteArray bytes = test::readFile(asset(name));
    result.listing = list(bytes, name);
    const Reader read = [bytes](qint64 offset, qint64 length) { return bytes.mid(qsizetype(offset), qsizetype(length)); };
    std::vector<int> files;
    for (int i = 0; i < int(result.listing.entries.size()); ++i)
        if (!result.listing.entries[size_t(i)].directory)
            files.push_back(i);
    const std::atomic_bool cancelled{false};
    unpackEntries(
        result.listing, files, read, bytes.size(),
        [&](int entry) -> Sink {
            const QString path = result.listing.entries[size_t(entry)].path;
            result.files[path]; // an empty file is there too
            return [&result, path](const char *data, qint64 length) {
                result.files[path].append(data, qsizetype(length));
                return true;
            };
        },
        [&](int entry, const QString &error) {
            if (!error.isEmpty()) {
                result.errors.insert(result.listing.entries[size_t(entry)].path, error);
                result.files.remove(result.listing.entries[size_t(entry)].path);
            }
        },
        cancelled);
    return result;
}

// make_msi_samples.py's file contents: "<name> 0 <name> 1 ..." cut to the size.
QByteArray msiContent(const QByteArray &name, int size)
{
    QByteArray out;
    for (int i = 0; out.size() < size; ++i)
        out += name + ' ' + QByteArray::number(i) + ' ';
    return out.left(size);
}

// lcg_bytes() and x86_like() of make_msi_samples.py (the LZX samples).
QByteArray lcgBytes(quint32 seed, int size)
{
    QByteArray out(size, '\0');
    quint32 state = seed;
    for (int i = 0; i < size; ++i) {
        state = state * 1103515245u + 12345u;
        out[i] = char((state >> 16) & 0xFF);
    }
    return out;
}

QByteArray x86Like(int size)
{
    std::vector<QByteArray> runs;
    for (int seed = 1; seed <= 8; ++seed)
        runs.push_back(lcgBytes(quint32(seed), 40 + seed * 7));
    QByteArray out;
    for (int i = 0; out.size() < size; ++i) {
        out += runs[size_t(i) % runs.size()];
        const qint32 target = (i * 977) % 4096 - 1024;
        const qint32 relative = target - qint32(out.size());
        out += char(-24); // 0xE8, a call
        for (int k = 0; k < 4; ++k)
            out += char((quint32(relative) >> (8 * k)) & 0xFF);
    }
    return out.left(size);
}

// noise() of make_lzh_arj_iso_samples.py: bytes that do not compress.
QByteArray noise(int size, quint32 seed)
{
    QByteArray out;
    quint32 x = seed;
    while (out.size() < size) {
        x = (x * 1103515245u + 12345u) & 0x7FFFFFFFu;
        out.append(char((x >> 16) & 0xFF));
    }
    return out;
}

// What the samples of make_lzh_arj_iso_samples.py hold: path -> (method, content).
using Expected = QList<std::tuple<QString, QString, QByteArray>>;

void checkSample(const QString &file, const Expected &expected, const QStringList &folders, ArchiveKind kind)
{
    const Unpacked unpacked = unpackAll(file);
    QCOMPARE(unpacked.listing.kind, kind);
    QVERIFY2(unpacked.listing.error.isEmpty(), qPrintable(unpacked.listing.error));
    QStringList seenFolders;
    for (const ArchiveEntry &e : unpacked.listing.entries)
        if (e.directory)
            seenFolders << e.path;
    seenFolders.sort();
    QStringList wantedFolders = folders;
    wantedFolders.sort();
    QCOMPARE(seenFolders, wantedFolders);
    for (const auto &[path, method, bytes] : expected) {
        const auto it = std::find_if(unpacked.listing.entries.begin(), unpacked.listing.entries.end(),
                                     [&](const ArchiveEntry &e) { return e.path == path; });
        QVERIFY2(it != unpacked.listing.entries.end(), qPrintable(file + ": " + path + " is missing"));
        QCOMPARE(it->size, qint64(bytes.size()));
        if (!method.isEmpty())
            QCOMPARE(it->method, method);
        QVERIFY2(unpacked.errors.value(path).isEmpty(), qPrintable(path + ": " + unpacked.errors.value(path)));
        QVERIFY2(unpacked.files.value(path) == bytes, qPrintable(file + ": " + path));
    }
}

} // namespace

#ifdef Q_OS_WIN
#define EXE_SUFFIX ".exe"
#else
#define EXE_SUFFIX ""
#endif

class TestArchives : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    // By content, never by the name: a ZIP called .json is a ZIP, text is no archive.
    void archivesAreRecognizedByTheirContent()
    {
        QCOMPARE(listFile("archives/savegame.json").kind, ArchiveKind::Zip);
        QCOMPARE(listFile("archives/sfx.exe").kind, ArchiveKind::Zip); // a program with a ZIP at its end
        QCOMPARE(listFile("archives/bundle.tar").kind, ArchiveKind::Tar);
        QCOMPARE(listFile("archives/bundle.tar.gz").kind, ArchiveKind::TarGzip);
        QCOMPARE(listFile("archives/report.gz").kind, ArchiveKind::Gzip);
        QCOMPARE(listFile("binary-formats/archive4.rar").kind, ArchiveKind::Rar4);
        QCOMPARE(listFile("binary-formats/archive5.rar").kind, ArchiveKind::Rar5);
        QCOMPARE(listFile("binary-formats/setup.cab").kind, ArchiveKind::Cab);
        QCOMPARE(listFile("binary-formats/archive.7z").kind, ArchiveKind::SevenZip);
        QCOMPARE(listFile("archives/solid.7z").kind, ArchiveKind::SevenZip);
        QCOMPARE(listFile("archives/bundle.tar.xz").kind, ArchiveKind::TarXz);
        QCOMPARE(listFile("archives/bundle.tar.bz2").kind, ArchiveKind::TarBzip2);
        QCOMPARE(listFile("archives/content.bin.xz").kind, ArchiveKind::Xz);
        QCOMPARE(listFile("archives/content.bin.bz2").kind, ArchiveKind::Bzip2);
        QCOMPARE(detectArchive("{\"a\": 1}\n"), ArchiveKind::None);
        QCOMPARE(detectArchive(QByteArray(512, 'x')), ArchiveKind::None);
        QCOMPARE(detectArchive(QByteArray("MZ") + QByteArray(600, '\0'), QByteArray(100, '\0')), ArchiveKind::None);
    }

    void zipEntries()
    {
        const ArchiveListing listing = listFile("archives/mixed.zip");
        QVERIFY2(listing.error.isEmpty(), qPrintable(listing.error));
        QCOMPARE(paths(listing), (QStringList{"readme.txt", "docs", "docs/manual.txt", "src/main/app.c", QString::fromUtf8("Größe ä.txt")}));
        const ArchiveEntry *readme = find(listing, "readme.txt");
        QCOMPARE(readme->size, qint64(12));
        QCOMPARE(readme->packedSize, qint64(12));
        QCOMPARE(readme->method, QStringLiteral("Store"));
        QCOMPARE(readme->offset, qint64(0)); // its local header
        QCOMPARE(readme->modified, QDateTime(QDate(2024, 5, 17), QTime(13, 45, 30)));
        const ArchiveEntry *manual = find(listing, "docs/manual.txt");
        QCOMPARE(manual->size, qint64(20000));
        QVERIFY(manual->packedSize > 0 && manual->packedSize < 20000);
        QCOMPARE(manual->method, QStringLiteral("Deflate"));
        QCOMPARE(test::readFile(asset("archives/mixed.zip")).mid(qsizetype(manual->offset), 4), QByteArray("PK\x03\x04"));
        QVERIFY(find(listing, "docs")->directory);
        QVERIFY(!manual->directory && !manual->encrypted);
    }

    void zipSpecialCases()
    {
        const ArchiveListing legacy = listFile("archives/legacy-cp437.zip");
        QCOMPARE(paths(legacy), QStringList{QString::fromUtf8("ärger.txt")});
        const ArchiveListing encrypted = listFile("archives/encrypted.zip");
        QVERIFY(encrypted.entries.at(0).encrypted);
        const ArchiveListing zip64 = listFile("archives/zip64.zip");
        QVERIFY2(zip64.error.isEmpty(), qPrintable(zip64.error));
        QCOMPARE(paths(zip64), QStringList{"big.bin"});
        QCOMPARE(zip64.entries[0].size, qint64(11));
        const ArchiveListing sfx = listFile("archives/sfx.exe");
        QCOMPARE(paths(sfx), QStringList{"inside.txt"});
        QCOMPARE(sfx.entries[0].offset, qint64(1024)); // after the program
        const ArchiveListing save = listFile("archives/savegame.json");
        QCOMPARE(paths(save), QStringList{"SaveData.json"});
        // Cut off: the directory at the end is missing.
        const QByteArray mixed = test::readFile(asset("archives/mixed.zip"));
        QVERIFY(!list(mixed.left(mixed.size() / 2)).error.isEmpty());
    }

    void tarEntries_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<bool>("compressed");
        QTest::newRow("pax") << "archives/bundle.tar" << false;
        QTest::newRow("gnu") << "archives/gnu.tar" << false;
        QTest::newRow("gzip") << "archives/bundle.tar.gz" << true;
        QTest::newRow("stored blocks") << "archives/stored.tar.gz" << true;
        QTest::newRow("two members") << "archives/members.tar.gz" << true;
        QTest::newRow("xz") << "archives/bundle.tar.xz" << true;
        QTest::newRow("bzip2") << "archives/bundle.tar.bz2" << true;
    }

    void tarEntries()
    {
        QFETCH(QString, file);
        QFETCH(bool, compressed);
        const ArchiveListing listing = listFile(file);
        QVERIFY2(listing.error.isEmpty(), qPrintable(listing.error));
        const QString deep = QStringLiteral("project/") + QStringLiteral("deep/").repeated(20) + QStringLiteral("long-name.txt");
        QCOMPARE(paths(listing), (QStringList{"project", "project/notes.txt", deep, "project/latest", QString::fromUtf8("project/übersicht.md")}));
        QVERIFY(listing.entries[0].directory);
        const ArchiveEntry *notes = find(listing, "project/notes.txt");
        QCOMPARE(notes->size, qint64(5000));
        QCOMPARE(notes->modified, QDateTime::fromSecsSinceEpoch(1700000000));
        QCOMPARE(find(listing, "project/latest")->link, QStringLiteral("notes.txt"));
        if (compressed) {
            QCOMPARE(notes->offset, qint64(-1)); // inside the compressed data
        } else {
            QCOMPARE(test::readFile(asset(file)).mid(qsizetype(notes->offset), 17), QByteArray("project/notes.txt"));
        }
    }

    // A TAR header with a negative size (base-256, all bits set) skipped backwards to the same
    // header again and again; an old LZ4 block asked for 4 GB. Both are errors now.
    void damagedSizes()
    {
        QByteArray header(512, '\0');
        std::memcpy(header.data(), "a.txt", 5);
        std::memcpy(header.data() + 100, "0000644", 7);
        std::memset(header.data() + 124, '\xFF', 12); // size: base-256, negative
        header[156] = '0';
        std::memcpy(header.data() + 257, "ustar\0" "00", 8);
        std::memset(header.data() + 148, ' ', 8);
        quint32 sum = 0;
        for (const char c : header)
            sum += uchar(c);
        const QByteArray checksum = QByteArray::number(sum, 8).rightJustified(6, '0') + '\0' + ' ';
        std::memcpy(header.data() + 148, checksum.constData(), 8);
        QElapsedTimer timer;
        timer.start();
        const ArchiveListing tar = list(header + QByteArray(1024, '\0'), "x.tar");
        QVERIFY(!tar.error.isEmpty());
        QVERIFY(timer.elapsed() < 5000);

        const QByteArray legacy = QByteArray("\x02\x21\x4C\x18", 4) + QByteArray("\xF0\xFF\xFF\xFF", 4) + QByteArray(16, 'x');
        const Reader read = [legacy](qint64 offset, qint64 length) { return legacy.mid(qsizetype(offset), qsizetype(length)); };
        ByteInput input(read, 0, legacy.size());
        Lz4FrameDecoder decoder(input);
        char buffer[64];
        QVERIFY(decoder.read(buffer, sizeof buffer) < 0);
        ByteInput small(read, 0, legacy.size());
        QCOMPARE(small.read(qint64(1) << 32).size(), legacy.size()); // never more than the input holds
    }

    void damagedGzipIsReported()
    {
        const ArchiveListing listing = listFile("archives/damaged.tar.gz");
        QCOMPARE(listing.kind, ArchiveKind::TarGzip);
        QVERIFY(listing.error.contains(QLatin1String("checksum")));
        QVERIFY(!listing.entries.empty()); // what was read before stays
    }

    void singleCompressedFiles()
    {
        const ArchiveListing report = listFile("archives/report.gz");
        QCOMPARE(paths(report), QStringList{"report.txt"}); // the name stored in the header
        QCOMPARE(report.entries[0].size, qint64(13));
        QCOMPARE(report.entries[0].modified, QDateTime::fromSecsSinceEpoch(1700000000));
        const ArchiveListing xz = listFile("binary-formats/notes.txt.xz");
        QCOMPARE(paths(xz), QStringList{"notes.txt"});
        QCOMPARE(xz.entries[0].size, qint64(9 * 50)); // from the index at the end
        const ArchiveListing zst = listFile("binary-formats/notes.txt.zst");
        QCOMPARE(zst.entries[0].size, qint64(10));
        const ArchiveListing bz2 = listFile("binary-formats/notes.txt.bz2");
        QCOMPARE(paths(bz2), QStringList{"notes.txt"});
        QCOMPARE(bz2.entries[0].size, qint64(12 * 50)); // BZIP2 does not say: counted
        QCOMPARE(listFile("archives/report.txt.bz2").entries[0].size, qint64(39));
        const ArchiveListing content = listFile("archives/content-two-streams.bin.bz2");
        QVERIFY2(content.error.isEmpty(), qPrintable(content.error));
        QCOMPARE(content.entries[0].size, qint64(325600));
        QVERIFY(!listFile("binary-formats/archive.7z").error.isEmpty()); // only a sketch of a header
    }

    // 7z archives written by make_archive_samples.py (checked with 7-Zip): a solid one with an
    // LZMA-packed header, folders, empty files and an umlaut; one file per method; encrypted.
    void sevenZipArchives()
    {
        const ArchiveListing solid = listFile("archives/solid.7z");
        QVERIFY2(solid.error.isEmpty(), qPrintable(solid.error));
        QCOMPARE(paths(solid), (QStringList{"docs", "docs/readme.txt", QString::fromUtf8("data/Übersicht.csv"), "notes.txt", "empty.txt"}));
        QVERIFY(solid.entries[0].directory);
        const QList<qint64> sizes{-1, 5000, 26, 20000, 0};
        for (int i = 0; i < 5; ++i)
            QCOMPARE(solid.entries[size_t(i)].size, sizes[i]);
        QVERIFY(!solid.entries[4].directory);
        QCOMPARE(solid.entries[1].method, QStringLiteral("LZMA2"));
        QCOMPARE(solid.entries[1].offset, qint64(-1)); // shares its data with others
        QCOMPARE(solid.entries[1].modified, QDateTime::fromSecsSinceEpoch(1700000000));

        const QByteArray methodsFile = test::readFile(asset("archives/methods.7z"));
        const ArchiveListing methods = listFile("archives/methods.7z");
        QVERIFY2(methods.error.isEmpty(), qPrintable(methods.error));
        QCOMPARE(paths(methods), (QStringList{"stored.txt", "lzma.txt", "program.bin", "deflate.txt", "bzip2.txt", "secret.txt"}));
        const QStringList names{"Copy", "LZMA", "LZMA2 BCJ", "Deflate", "BZip2", "AES LZMA2"};
        for (int i = 0; i < 6; ++i)
            QCOMPARE(methods.entries[size_t(i)].method, names[i]);
        QVERIFY(methods.entries[5].encrypted && !methods.entries[4].encrypted);
        const ArchiveEntry &stored = methods.entries[0];
        QCOMPARE(stored.packedSize, qint64(26));
        QCOMPARE(methodsFile.mid(qsizetype(stored.offset), 10), QByteArray("name;value")); // its own data
        QCOMPARE(methods.entries[2].size, qint64(30000));

        const ArchiveListing locked = listFile("archives/encrypted-names.7z");
        QVERIFY(locked.entries.empty());
        QVERIFY2(locked.error.contains(QLatin1String("password")), qPrintable(locked.error));
        const ArchiveListing empty = listFile("archives/empty.7z");
        QVERIFY(empty.entries.empty() && empty.error.isEmpty());
        // Cut off or damaged: an error, no crash.
        QVERIFY(!list(test::readFile(asset("archives/solid.7z")).left(600)).error.isEmpty());
        QByteArray damaged = test::readFile(asset("archives/solid.7z"));
        for (qsizetype i = 40; i < damaged.size(); i += 5)
            damaged[i] = char(damaged[i] ^ 0x33);
        QVERIFY(!list(damaged).error.isEmpty());
    }

    // An MSI package written by msi.dll (make_msi_samples.py): the files it installs, in
    // sequence order, with standard folders in brackets, long names, "." folders; files in a
    // cabinet or outside the package. Also after a bootstrapper program.
    void msiPackages()
    {
        for (const QString file : {"archives/msi/sample.msi", "archives/msi-in-exe.exe"}) {
            const ArchiveListing msi = listFile(file);
            QCOMPARE(msi.kind, ArchiveKind::Msi);
            QVERIFY2(msi.error.isEmpty(), qPrintable(msi.error));
            QCOMPARE(paths(msi), (QStringList{"[ProgramFilesFolder]/wplus Sample/app.exe", "[ProgramFilesFolder]/wplus Sample/Docs/readme.txt",
                                              QString::fromUtf8("[ProgramFilesFolder]/wplus Sample/Docs/Übersicht.txt"),
                                              "[AppDataFolder]/wplus Sample/settings.json", "[ProgramFilesFolder]/wplus Sample/extern.dat"}));
            const QList<qint64> sizes{1024, 21, 300, 18, 70000};
            for (int i = 0; i < 5; ++i)
                QCOMPARE(msi.entries[size_t(i)].size, sizes[i]);
            QCOMPARE(msi.entries[0].method, QStringLiteral("CAB MSZIP")); // in the cabinet stream
            QCOMPARE(msi.entries[4].method, QStringLiteral("Outside the package"));
        }
    }

    // Other OLE compound files (old Office files, .msg): storages as folders, streams as files,
    // small ones in the mini stream; 4096-byte sectors (make_archive_samples.py, checked with 7-Zip).
    void compoundFiles()
    {
        const QByteArray bytes = test::readFile(asset("archives/storage.ole"));
        const ArchiveListing ole = listFile("archives/storage.ole");
        QCOMPARE(ole.kind, ArchiveKind::CompoundFile);
        QVERIFY2(ole.error.isEmpty(), qPrintable(ole.error));
        QStringList all = paths(ole);
        all.sort();
        QCOMPARE(all, (QStringList{"Storage1", "Storage1/inner.txt", "big.bin", "empty", QString::fromUtf8("␅SummaryInformation")}));
        QVERIFY(find(ole, "Storage1")->directory);
        QCOMPARE(find(ole, "Storage1")->modified, QDateTime::fromSecsSinceEpoch(1700000000));
        const ArchiveEntry *inner = find(ole, "Storage1/inner.txt");
        QCOMPARE(inner->size, qint64(17));
        QCOMPARE(bytes.mid(qsizetype(inner->offset), 17), QByteArray("inside a storage\n")); // in the mini stream
        const ArchiveEntry *big = find(ole, "big.bin");
        QCOMPARE(big->size, qint64(9000));
        QVERIFY(big->offset > 0 && big->offset % 4096 == 0); // in its own sectors: text words
        QVERIFY(bytes[qsizetype(big->offset)] >= 'a' && bytes[qsizetype(big->offset)] <= 'z');
        QCOMPARE(find(ole, "empty")->size, qint64(0));
        // Cut off or damaged: an error, no crash.
        QVERIFY(!list(bytes.left(300)).error.isEmpty());
        QByteArray damaged = bytes;
        for (qsizetype i = 512; i < damaged.size(); i += 3)
            damaged[i] = char(damaged[i] ^ 0x77);
        list(damaged);
        const QByteArray msi = test::readFile(asset("archives/msi/sample.msi"));
        QVERIFY(!list(msi.left(msi.size() / 2)).error.isEmpty() || list(msi.left(msi.size() / 2)).entries.size() < 5);
    }

    // Our LZMA, LZMA2, x86 filter and BZIP2 decoders against what Python's lzma and bz2 wrote,
    // compared with the original (XZ and BZIP2 also check their checksums).
    void decodersMatchTheOriginal_data()
    {
        QTest::addColumn<QString>("file");
        QTest::newRow("xz") << "content.bin.xz";
        QTest::newRow("xz with x86 filter") << "content-x86.bin.xz";
        QTest::newRow("xz two streams") << "content-two-streams.bin.xz";
        QTest::newRow("lzma end marker") << "content.bin.lzma";
        QTest::newRow("bzip2") << "content.bin.bz2";
        QTest::newRow("bzip2 two streams") << "content-two-streams.bin.bz2";
    }
    void decodersMatchTheOriginal()
    {
        QFETCH(QString, file);
        const QByteArray original = test::readFile(asset("archives/content.bin"));
        QVERIFY(original.size() > 300000);
        const QByteArray data = test::readFile(asset("archives/" + file));
        const Reader read = [data](qint64 offset, qint64 length) { return data.mid(qsizetype(offset), qsizetype(length)); };
        const auto decode = [](Decoder &decoder) {
            QByteArray out;
            char buffer[1531]; // an odd size: matches cross the reads
            for (qint64 got; (got = decoder.read(buffer, sizeof buffer)) > 0;)
                out.append(buffer, qsizetype(got));
            return out;
        };
        ByteInput input(read, 0, data.size());
        std::unique_ptr<Decoder> decoder;
        if (file.endsWith(".xz")) {
            decoder = std::make_unique<XzStream>(read, data.size());
        } else if (file.endsWith(".bz2")) {
            decoder = std::make_unique<Bzip2Decoder>(input);
        } else { // .lzma: properties, dictionary, size (unknown: -1)
            const QByteArray head = data.left(13);
            QCOMPARE(qint64(le(head, 5, 8)), qint64(-1));
            input.seek(13);
            decoder = std::make_unique<LzmaDecoder>(input, uchar(head[0]), quint32(le(head, 1, 4)));
        }
        const QByteArray out = decode(*decoder);
        QVERIFY2(decoder->error().isEmpty(), qPrintable(decoder->error()));
        QVERIFY(decoder->finished());
        QCOMPARE(out.size(), original.size());
        QVERIFY(out == original);

        // Damaged: an error (or a checksum that does not match), never a crash.
        QByteArray broken = data;
        for (qsizetype i = 64; i < broken.size() - 16; i += 997)
            broken[i] = char(broken[i] ^ 0x5A);
        const Reader readBroken = [broken](qint64 offset, qint64 length) { return broken.mid(qsizetype(offset), qsizetype(length)); };
        ByteInput brokenInput(readBroken, file.endsWith(".lzma") ? 13 : 0, broken.size());
        std::unique_ptr<Decoder> bad;
        if (file.endsWith(".xz"))
            bad = std::make_unique<XzStream>(readBroken, broken.size());
        else if (file.endsWith(".bz2"))
            bad = std::make_unique<Bzip2Decoder>(brokenInput);
        else
            bad = std::make_unique<LzmaDecoder>(brokenInput, uchar(broken[0]), quint32(le(broken, 1, 4)));
        const QByteArray badOut = decode(*bad);
        QVERIFY(badOut != original);
        if (!file.endsWith(".lzma")) // LZMA alone has no checksum
            QVERIFY(!bad->error().isEmpty());
    }

    void rarAndCab()
    {
        const ArchiveListing rar5 = listFile("binary-formats/archive5.rar");
        QVERIFY2(rar5.error.isEmpty(), qPrintable(rar5.error));
        QCOMPARE(paths(rar5), QStringList{"hello.txt"});
        QCOMPARE(rar5.entries[0].size, qint64(5));
        QCOMPARE(rar5.entries[0].packedSize, qint64(5));
        QCOMPARE(rar5.entries[0].method, QStringLiteral("Store"));
        const ArchiveListing rar4 = listFile("binary-formats/archive4.rar");
        QVERIFY2(rar4.error.isEmpty(), qPrintable(rar4.error));
        QCOMPARE(paths(rar4), QStringList{"old.txt"});
        QCOMPARE(rar4.entries[0].size, qint64(3));
        QCOMPARE(rar4.entries[0].method, QStringLiteral("Store"));
        const ArchiveListing cab = listFile("binary-formats/setup.cab");
        QVERIFY2(cab.error.isEmpty(), qPrintable(cab.error));
        QCOMPARE(paths(cab), QStringList{"hello.txt"});
        QCOMPARE(cab.entries[0].size, qint64(9));
        QCOMPARE(cab.entries[0].method, QStringLiteral("Store"));
    }

    // Archives inside Windows programs: self-extractors, IExpress, WiX Burn, signed ZIP SFX.
    void archivesInPrograms()
    {
        // Signatures in the code are no archives.
        QCOMPARE(listFile("archives/plain.exe").kind, ArchiveKind::None);

        const QByteArray rarSfx = test::readFile(asset("archives/rar-sfx.exe"));
        const ArchiveListing rar = listFile("archives/rar-sfx.exe");
        QCOMPARE(rar.kind, ArchiveKind::Rar5);
        QVERIFY2(rar.error.isEmpty(), qPrintable(rar.error));
        QCOMPARE(paths(rar), QStringList{"hello.txt"});
        QCOMPARE(rarSfx.mid(0x400, 4), QByteArray("Rar!")); // the archive right after the sections
        QVERIFY(rar.entries[0].offset > 0x400);
        QVERIFY(rar.note.contains("0x400"));

        const ArchiveListing sevenZip = listFile("archives/7z-sfx.exe");
        QCOMPARE(sevenZip.kind, ArchiveKind::SevenZip);
        QVERIFY2(sevenZip.error.isEmpty(), qPrintable(sevenZip.error));
        QCOMPARE(paths(sevenZip), paths(listFile("archives/solid.7z")));

        const ArchiveListing iexpress = listFile("archives/iexpress.exe");
        QCOMPARE(iexpress.kind, ArchiveKind::Cab);
        QCOMPARE(paths(iexpress), QStringList{"driver.inf"});

        const ArchiveListing burn = listFile("archives/burn.exe");
        QCOMPARE(burn.kind, ArchiveKind::Program);
        QVERIFY2(burn.error.isEmpty(), qPrintable(burn.error));
        const QStringList burnPaths = paths(burn);
        QCOMPARE(burnPaths.size(), 4); // two folders, one file each
        QVERIFY(burnPaths[0].startsWith("CAB") && burn.entries[0].directory);
        QCOMPARE(burnPaths[1], burnPaths[0] + "/ux.dll");
        QVERIFY(burnPaths[2].startsWith("CAB") && burnPaths[2] != burnPaths[0]);
        QCOMPARE(burnPaths[3], burnPaths[2] + "/package.msi");

        const ArchiveListing signedZip = listFile("archives/signed-zip.exe");
        QCOMPARE(signedZip.kind, ArchiveKind::Zip);
        QVERIFY2(signedZip.error.isEmpty(), qPrintable(signedZip.error));
        QCOMPARE(paths(signedZip), QStringList{"setup/readme.txt"});
        QCOMPARE(test::readFile(asset("archives/signed-zip.exe")).mid(qsizetype(signedZip.entries[0].offset), 4),
                 QByteArray("PK\x03\x04"));

        // Only the start of an NSIS installer: named, but its header is missing.
        const ArchiveListing nsis = listFile("archives/nsis.exe");
        QVERIFY(nsis.kind == ArchiveKind::Nsis || nsis.kind == ArchiveKind::NsisBi);
        QVERIFY(nsis.entries.empty());
        QVERIFY(!nsis.error.isEmpty());
    }

    // NSIS installers (made by NSISBI's makensis, tools/testassets/make_nsis_samples.py; the
    // classic ones turned into 32-bit form): the files from SetOutPath and File, each once.
    void nsisInstallers_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<ArchiveKind>("kind");
        QTest::addColumn<bool>("solid");
        QTest::addColumn<QString>("method");
        QTest::newRow("NSISBI Unicode") << "zlib.exe" << ArchiveKind::NsisBi << false << "Deflate";
        QTest::newRow("NSISBI ANSI") << "zlib-ansi.exe" << ArchiveKind::NsisBi << false << "Deflate";
        QTest::newRow("NSISBI solid") << "zlib-solid.exe" << ArchiveKind::NsisBi << true << "Deflate";
        QTest::newRow("classic Unicode") << "classic.exe" << ArchiveKind::Nsis << false << "Deflate";
        QTest::newRow("classic ANSI") << "classic-ansi.exe" << ArchiveKind::Nsis << false << "Deflate";
        QTest::newRow("LZMA") << "lzma.exe" << ArchiveKind::NsisBi << false << "LZMA";
        QTest::newRow("LZMA solid") << "lzma-solid.exe" << ArchiveKind::NsisBi << true << "LZMA";
        QTest::newRow("BZIP2") << "bzip2.exe" << ArchiveKind::NsisBi << false << "BZIP2";
        QTest::newRow("BZIP2 solid") << "bzip2-solid.exe" << ArchiveKind::NsisBi << true << "BZIP2";
        QTest::newRow("LZ4") << "lz4.exe" << ArchiveKind::NsisBi << false << "LZ4";
        QTest::newRow("LZ4 solid") << "lz4-solid.exe" << ArchiveKind::NsisBi << true << "LZ4";
    }
    void nsisInstallers()
    {
        QFETCH(QString, file);
        QFETCH(ArchiveKind, kind);
        QFETCH(bool, solid);
        QFETCH(QString, method);
        if (nsisSampleMissing("archives/nsis/" + file))
            QSKIP("sample missing (virus scanner)");
        const QByteArray bytes = test::readFile(asset("archives/nsis/" + file));
        const ArchiveListing listing = listFile("archives/nsis/" + file);
        QCOMPARE(listing.kind, kind);
        QVERIFY2(listing.error.isEmpty(), qPrintable(listing.error));
        QCOMPARE(paths(listing), (QStringList{"$INSTDIR/readme.txt", "$INSTDIR/app.ini", QString::fromUtf8("$INSTDIR/docs/Übersicht/manual.txt"),
                                              "$APPDATA/wplus-sample/settings.json", "[NSIS].nsi"}));
        // The decompiled script: both sections with their SetOutPath and File lines.
        QString error;
        const QString script = QString::fromUtf8(unpackEntry(listing, 4, readerOf(bytes), bytes.size(), error));
        QVERIFY2(error.isEmpty(), qPrintable(error));
        for (const char *line : {"Section \"Main\"", "  SetOutPath \"$INSTDIR\"", "  File \"readme.txt\"",
                                 "  SetOutPath \"$APPDATA\\wplus-sample\"", "Section \"Again\"", "SectionEnd"})
            QVERIFY2(script.contains(QString::fromUtf8(line)), qPrintable(script));
        const QList<qint64> sizes{21, 800, 16690, 18};
        for (int i = 0; i < 4; ++i) {
            const ArchiveEntry &entry = listing.entries[size_t(i)];
            QCOMPARE(entry.size, sizes[i]);
            QVERIFY(entry.modified.isValid());
            QVERIFY(!entry.method.isEmpty());
            if (solid) {
                QCOMPARE(entry.offset, qint64(-1));
            } else { // the data block: its length, then the data
                QVERIFY(entry.offset > 0 && entry.packedSize > 0);
                const int lengthSize = kind == ArchiveKind::NsisBi ? 8 : 4;
                const quint64 mask = lengthSize == 8 ? ~(quint64(1) << 63) : 0x7FFFFFFFu;
                QCOMPARE(qint64(le(bytes, qsizetype(entry.offset), lengthSize) & mask), entry.packedSize);
            }
        }
        if (!solid) {
            QCOMPARE(listing.entries[0].method, QStringLiteral("Store")); // too small to compress
            QCOMPARE(listing.entries[2].method, method);
            QVERIFY(listing.entries[2].packedSize < 16690);
        } else {
            QCOMPARE(listing.entries[2].method, method);
        }
    }

    // The script of an installer made by NSIS 3.09 (tools/testassets/nsis/script.nsi): functions
    // with labels and jumps, callbacks by name, registry, shortcuts, calls, ExecWait.
    void nsisScript()
    {
        if (nsisSampleMissing("archives/nsis/script.exe"))
            QSKIP("sample missing (virus scanner)");
        const QByteArray bytes = test::readFile(asset("archives/nsis/script.exe"));
        const ArchiveListing listing = listFile("archives/nsis/script.exe");
        QVERIFY2(listing.error.isEmpty(), qPrintable(listing.error));
        QCOMPARE(listing.entries.back().path, QStringLiteral("[NSIS].nsi"));
        QString error;
        const QString script = QString::fromUtf8(unpackEntry(listing, int(listing.entries.size()) - 1, readerOf(bytes), bytes.size(), error));
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(script.startsWith(QChar(0xFEFF)) || script.startsWith(QStringLiteral("; Decompiled")));
        const QStringList expected{
            "InstallDir \"$PROGRAMFILES\\wplus-script\"",
            "Var var0",
            "Function .onInit",
            "  StrCpy $var0 \"0\"",
            "  ReadRegStr $0 HKLM \"Software\\wplus\" \"Path\"",
            "  StrCmp \"$0\" \"\" label_5 0",
            "  MessageBox MB_YESNO \"Already installed in $0. Continue?\" IDYES label_5",
            "  label_5:",
            "  IfFileExists \"$INSTDIR\\wplus.exe\" 0 label_8",
            "  IntCmp \"$1\" \"3\" label_10 label_10 label_11",
            "  Abort \"Too short\"",
            "  IntOp $var0 \"$var0\" + \"1\"",
            "  Pop $2",
            "Section \"Main\"",
            "  File \"script-readme.txt\"",
            "  WriteRegStr HKCU \"Software\\wplus\" \"Path\" \"$INSTDIR\"",
            "  WriteRegDWORD HKCU \"Software\\wplus\" \"Runs\" \"7\"",
            "  CreateShortCut \"$DESKTOP\\w+.lnk\" \"$INSTDIR\\wplus.exe\" \"\" \"\"",
            "  ExecWait \"$\\\"$INSTDIR\\setup.exe$\\\" /quiet\" $1",
            "  WriteINIStr \"$INSTDIR\\app.ini\" \"app\" \"lang\" \"de\"",
            "  ReadINIStr $3 \"$INSTDIR\\app.ini\" \"app\" \"lang\"",
            "  FileOpen $4 \"$INSTDIR\\log.txt\" w",
            "  FileWrite $4 \"installed$\\r$\\n\"",
            "  ExpandEnvStrings $5 \"%WINDIR%\"",
            "  ExecShell \"open\" \"https://example.org\" \"\"",
            "  WriteUninstaller \"$INSTDIR\\uninstall.exe\"",
            "SectionEnd",
        };
        // In this order, each on a line of its own.
        const QStringList lines = script.split(QStringLiteral("\r\n"));
        qsizetype at = 0;
        for (const QString &line : expected) {
            const qsizetype found = lines.indexOf(line, at);
            QVERIFY2(found >= 0, qPrintable(line + QStringLiteral("\n---\n") + script));
            at = found + 1;
        }
        // Calls name the function they call; the page's leave function is one of its own.
        QVERIFY(script.contains(QStringLiteral("  Call func_")));
        QCOMPARE(script.count(QStringLiteral("\r\nFunction ")), 3);
    }

    // Zstandard (step 4): our decoder against what the zstd program wrote (make_zstd_samples.py):
    // checksums, many blocks, skippable and several frames, RLE and raw blocks, an empty frame.
    void zstandard_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("original");
        QTest::newRow("level 3, checksum") << "content.bin.zst" << "../content.bin";
        QTest::newRow("level 19") << "content-19.bin.zst" << "../content.bin";
        QTest::newRow("1 KB blocks") << "content-blocks.bin.zst" << "../content.bin";
        QTest::newRow("1 KB window") << "content-window.bin.zst" << "../content.bin";
        QTest::newRow("skippable, two frames, no size") << "content-stream.bin.zst" << "../content.bin"; // size counted
        QTest::newRow("runs") << "pattern.bin.zst" << "pattern.bin";
        QTest::newRow("noise") << "random.bin.zst" << "random.bin";
    }
    void zstandard()
    {
        QFETCH(QString, file);
        QFETCH(QString, original);
        const QByteArray expected = test::readFile(asset("archives/zstd/" + original));
        QVERIFY(!expected.isEmpty());
        const QByteArray data = test::readFile(asset("archives/zstd/" + file));
        const auto decodeAll = [](const QByteArray &bytes, QString &error) {
            const Reader read = [bytes](qint64 offset, qint64 length) { return bytes.mid(qsizetype(offset), qsizetype(length)); };
            ByteInput input(read, 0, bytes.size());
            ZstdDecoder decoder(input);
            QByteArray out;
            char buffer[1531]; // an odd size: blocks cross the reads
            qint64 got;
            while ((got = decoder.read(buffer, sizeof buffer)) > 0)
                out.append(buffer, qsizetype(got));
            error = got < 0 ? decoder.error() : QString();
            if (got == 0 && !decoder.finished())
                error = QStringLiteral("not finished");
            return out;
        };
        QString error;
        const QByteArray out = decodeAll(data, error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(out.size(), expected.size());
        QVERIFY(out == expected);

        // Listed as one file; its size from the frame headers, or counted.
        const ArchiveListing listing = listFile("archives/zstd/" + file);
        QCOMPARE(listing.kind, ArchiveKind::Zstd);
        QVERIFY2(listing.error.isEmpty(), qPrintable(listing.error));
        QCOMPARE(listing.entries.size(), size_t(1));
        QCOMPARE(listing.entries[0].size, qint64(expected.size()));
        QCOMPARE(listing.entries[0].path, file.chopped(4));
        QCOMPARE(listing.entries[0].method, QStringLiteral("Zstandard"));

        // Damaged or cut off: an error (the checksum, the bits), never a crash.
        QByteArray broken = data;
        for (qsizetype i = 40; i < broken.size() - 8; i += 397)
            broken[i] = char(broken[i] ^ 0x5A);
        QString brokenError;
        const QByteArray brokenOut = decodeAll(broken, brokenError);
        QVERIFY(brokenOut != expected);
        QString cutError;
        decodeAll(data.left(data.size() * 2 / 3), cutError);
        QVERIFY(!cutError.isEmpty());
        for (qsizetype i = 0; i < 300; ++i) { // single bytes changed near the start
            QByteArray flipped = data;
            flipped[qsizetype(i * 7919) % flipped.size()] ^= char(1 << (i % 8));
            QString ignored;
            decodeAll(flipped, ignored);
        }
    }

    void zstandardTarAndEmpty()
    {
        const ArchiveListing tar = listFile("archives/zstd/bundle.tar.zst");
        QCOMPARE(tar.kind, ArchiveKind::TarZstd);
        QCOMPARE(kindName(tar.kind), QStringLiteral("TAR + Zstandard"));
        QCOMPARE(unpackAll("archives/zstd/bundle.tar.zst").files.value("project/notes.txt"),
                 unpackAll("archives/bundle.tar").files.value("project/notes.txt"));

        const QByteArray empty = test::readFile(asset("archives/zstd/empty.zst"));
        QCOMPARE(detectArchive(empty), ArchiveKind::Zstd);
        const Unpacked unpacked = unpackAll("archives/zstd/empty.zst");
        QVERIFY2(unpacked.listing.error.isEmpty(), qPrintable(unpacked.listing.error));
        QCOMPARE(unpacked.listing.entries.size(), size_t(1));
        QCOMPARE(unpacked.listing.entries[0].size, qint64(0));
        QVERIFY(unpacked.errors.isEmpty());

        // A frame that needs a dictionary: refused with a sentence. Frame header: single segment,
        // a 1-byte dictionary id, a 1-byte content size.
        const QByteArray dictionary = QByteArray::fromHex("28B52FFD" "21" "07" "05" "01000000");
        QString error;
        const Reader read = [dictionary](qint64 o, qint64 l) { return dictionary.mid(qsizetype(o), qsizetype(l)); };
        ByteInput input(read, 0, dictionary.size());
        ZstdDecoder decoder(input);
        char buffer[16];
        QCOMPARE(decoder.read(buffer, sizeof buffer), qint64(-1));
        QVERIFY2(decoder.error().contains("dictionary"), qPrintable(decoder.error()));
    }

    // .lz4 files (LZ4 frame format): liblz4's output through zstd, and our own variants.
    void lz4Frames_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("original");
        QTest::addColumn<qint64>("listedSize"); // -1: counted
        QTest::newRow("liblz4 HC, linked, checksum") << "content.bin.lz4" << "../content.bin" << qint64(325600); // zstd writes the size of a file
        QTest::newRow("liblz4 fast") << "content-fast.bin.lz4" << "../content.bin" << qint64(325600);
        QTest::newRow("independent, size, block checksums") << "content-own.bin.lz4" << "../content.bin" << qint64(325600);
        QTest::newRow("linked blocks") << "content-linked.bin.lz4" << "../content.bin" << qint64(-1);
        QTest::newRow("4 MB blocks") << "content-big.bin.lz4" << "../content.bin" << qint64(325600);
        QTest::newRow("skippable, two frames, stored block") << "content-frames.bin.lz4" << "../content.bin" << qint64(-1);
        QTest::newRow("legacy format") << "content-legacy.bin.lz4" << "../content.bin" << qint64(-1);
        QTest::newRow("noise, stored blocks") << "random.bin.lz4" << "random.bin" << qint64(-1);
    }
    void lz4Frames()
    {
        QFETCH(QString, file);
        QFETCH(QString, original);
        QFETCH(qint64, listedSize);
        const QByteArray expected = test::readFile(asset("archives/lz4/" + original));
        QVERIFY(!expected.isEmpty());
        const QByteArray data = test::readFile(asset("archives/lz4/" + file));
        QCOMPARE(detectArchive(data.left(64)), ArchiveKind::Lz4);
        const auto decodeAll = [](const QByteArray &bytes, QString &error) {
            const Reader read = [bytes](qint64 offset, qint64 length) { return bytes.mid(qsizetype(offset), qsizetype(length)); };
            ByteInput input(read, 0, bytes.size());
            Lz4FrameDecoder decoder(input);
            QByteArray out;
            char buffer[1531]; // an odd size: blocks cross the reads
            qint64 got;
            while ((got = decoder.read(buffer, sizeof buffer)) > 0)
                out.append(buffer, qsizetype(got));
            error = got < 0 ? decoder.error() : QString();
            if (got == 0 && !decoder.finished())
                error = QStringLiteral("not finished");
            return out;
        };
        QString error;
        const QByteArray out = decodeAll(data, error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(out.size(), expected.size());
        QVERIFY(out == expected);

        const Reader read = [data](qint64 offset, qint64 length) { return data.mid(qsizetype(offset), qsizetype(length)); };
        QCOMPARE(lz4ContentSize(read, data.size()), listedSize);
        const ArchiveListing listing = listFile("archives/lz4/" + file);
        QCOMPARE(listing.kind, ArchiveKind::Lz4);
        QVERIFY2(listing.error.isEmpty(), qPrintable(listing.error));
        QCOMPARE(listing.entries.size(), size_t(1));
        QCOMPARE(listing.entries[0].size, qint64(expected.size()));
        QCOMPARE(listing.entries[0].path, file.chopped(4));
        QCOMPARE(listing.entries[0].method, QStringLiteral("LZ4"));
        QCOMPARE(unpackAll("archives/lz4/" + file).files.value(file.chopped(4)), expected);

        // Damaged or cut off: an error or other bytes, never a crash.
        QString cutError;
        decodeAll(data.left(data.size() * 2 / 3), cutError);
        QVERIFY(!cutError.isEmpty());
        for (qsizetype i = 0; i < 300; ++i) {
            QByteArray flipped = data;
            flipped[qsizetype(i * 7919) % flipped.size()] ^= char(1 << (i % 8));
            QString ignored;
            decodeAll(flipped, ignored);
        }
        if (file == "content.bin.lz4") { // the content checksum notices a changed literal
            QByteArray changed = data;
            changed[data.size() - 40] ^= 0x01;
            QString changedError;
            decodeAll(changed, changedError);
            QVERIFY(!changedError.isEmpty());
        }
    }

    void lz4TarEmptyAndDictionary()
    {
        const ArchiveListing tar = listFile("archives/lz4/bundle.tar.lz4");
        QCOMPARE(tar.kind, ArchiveKind::TarLz4);
        QCOMPARE(kindName(tar.kind), QStringLiteral("TAR + LZ4"));
        QCOMPARE(unpackAll("archives/lz4/bundle.tar.lz4").files.value("project/notes.txt"),
                 unpackAll("archives/bundle.tar").files.value("project/notes.txt"));

        const Unpacked empty = unpackAll("archives/lz4/empty.lz4");
        QVERIFY2(empty.listing.error.isEmpty(), qPrintable(empty.listing.error));
        QCOMPARE(empty.listing.kind, ArchiveKind::Lz4);
        QCOMPARE(empty.listing.entries.size(), size_t(1));
        QCOMPARE(empty.listing.entries[0].size, qint64(0));
        QVERIFY(empty.errors.isEmpty());

        // A frame with a dictionary id: refused with a sentence. FLG 0x61 (version 1, independent,
        // dictionary), BD 0x40, the id, the header checksum.
        QByteArray header = QByteArray::fromHex("6140" "01020304");
        header.append(char(Xxh32::of(header.constData(), header.size()) >> 8));
        const QByteArray dictionary = QByteArray::fromHex("04224D18") + header + QByteArray(4, '\0');
        const Reader read = [dictionary](qint64 o, qint64 l) { return dictionary.mid(qsizetype(o), qsizetype(l)); };
        ByteInput input(read, 0, dictionary.size());
        Lz4FrameDecoder decoder(input);
        char buffer[16];
        QCOMPARE(decoder.read(buffer, sizeof buffer), qint64(-1));
        QVERIFY2(decoder.error().contains("dictionary"), qPrintable(decoder.error()));

        // Not LZ4: a wrong version in the flags.
        QCOMPARE(detectArchive(QByteArray::fromHex("04224D18" "0040" "00000000")), ArchiveKind::None);
    }

    // PPMd variant H in 7z (7-Zip's output): small memories make the model glue its free blocks
    // and restart, which must happen exactly as when packing.
    void ppmd7_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("original");
        QTest::addColumn<int>("order");
        QTest::addColumn<quint32>("memory");
        QTest::newRow("order 6, 16 MB") << "text-o6.7z" << "text.txt" << 6 << quint32(16 << 20);
        QTest::newRow("order 32, 256 KB") << "text-o32-small.7z" << "text.txt" << 32 << quint32(256 << 10);
        QTest::newRow("order 24, 1 MB") << "text-o24-1m.7z" << "text.txt" << 24 << quint32(1 << 20);
        QTest::newRow("order 2, 64 KB") << "text-o2.7z" << "text.txt" << 2 << quint32(64 << 10);
        QTest::newRow("binary, order 8, 128 KB") << "binary-o8-small.7z" << "binary.bin" << 8 << quint32(128 << 10);
        QTest::newRow("binary, order 16, 8 MB") << "binary-o16.7z" << "binary.bin" << 16 << quint32(8 << 20);
    }
    void ppmd7()
    {
        QFETCH(QString, file);
        QFETCH(QString, original);
        QFETCH(int, order);
        QFETCH(quint32, memory);
        const QByteArray expected = test::readFile(asset("archives/ppmd/" + original));
        QVERIFY(!expected.isEmpty());
        const Unpacked unpacked = unpackAll("archives/ppmd/" + file);
        QVERIFY2(unpacked.listing.error.isEmpty(), qPrintable(unpacked.listing.error));
        QCOMPARE(unpacked.listing.entries.size(), size_t(1));
        QCOMPARE(unpacked.listing.entries[0].method, QStringLiteral("PPMd"));
        const PackedData &data = unpacked.listing.data[size_t(unpacked.listing.entries[0].data)];
        QCOMPARE(data.coders.size(), size_t(1));
        QCOMPARE(data.coders[0].method, PackedData::Method::Ppmd7);
        QCOMPARE(int(uchar(data.coders[0].properties[0])), order);
        QCOMPARE(quint32(le(data.coders[0].properties, 1, 4)), memory);
        QVERIFY2(unpacked.errors.isEmpty(), qPrintable(unpacked.errors.values().join("; ")));
        const QByteArray out = unpacked.files.value(original);
        QCOMPARE(out.size(), expected.size());
        QVERIFY(out == expected);

        // Damaged: an error or other bytes, never a crash.
        const QByteArray bytes = test::readFile(asset("archives/ppmd/" + file));
        const qint64 start = data.offset;
        for (int i = 0; i < 12; ++i) {
            QByteArray flipped = bytes;
            flipped[qsizetype(start + (i * 7919) % (bytes.size() - start - 200))] ^= char(1 << (i % 8));
            const Reader read = [flipped](qint64 o, qint64 l) { return flipped.mid(qsizetype(o), qsizetype(l)); };
            ByteInput input(read, start, flipped.size());
            Ppmd7Decoder decoder(input, order, memory, expected.size());
            std::vector<char> buffer(1 << 16);
            while (decoder.read(buffer.data(), qint64(buffer.size())) > 0) {
            }
        }
    }

    // PPMd variant I revision 1 in ZIP (method 98): restart and cut-off with a small memory.
    void ppmd8_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("original");
        QTest::addColumn<int>("restore"); // 0 restart, 1 cut off
        QTest::newRow("order 8, 16 MB") << "zip-o8.zip" << "text.txt" << 0;
        QTest::newRow("order 16, 1 MB, cut off") << "zip-o16-1m.zip" << "text.txt" << 1;
        QTest::newRow("order 4, 1 MB, restart") << "zip-o4-1m.zip" << "text.txt" << 0;
        QTest::newRow("binary, order 10, 1 MB, cut off") << "zip-binary-o10-1m.zip" << "binary.bin" << 1;
    }
    void ppmd8()
    {
        QFETCH(QString, file);
        QFETCH(QString, original);
        QFETCH(int, restore);
        const QByteArray expected = test::readFile(asset("archives/ppmd/" + original));
        QVERIFY(!expected.isEmpty());
        const QByteArray bytes = test::readFile(asset("archives/ppmd/" + file));
        const Unpacked unpacked = unpackAll("archives/ppmd/" + file);
        QVERIFY2(unpacked.listing.error.isEmpty(), qPrintable(unpacked.listing.error));
        QCOMPARE(unpacked.listing.entries.size(), size_t(1));
        QCOMPARE(unpacked.listing.entries[0].method, QStringLiteral("PPMd"));
        const PackedData &data = unpacked.listing.data[size_t(unpacked.listing.entries[0].data)];
        QCOMPARE(data.coders[0].method, PackedData::Method::Ppmd8);
        QVERIFY2(unpacked.errors.isEmpty(), qPrintable(unpacked.errors.values().join("; ")));
        const QByteArray out = unpacked.files.value(original);
        QCOMPARE(out.size(), expected.size());
        QVERIFY(out == expected);

        // The parameters lead the data: restore method in the top 4 bits.
        const qsizetype nameLength = qsizetype(le(bytes, 26, 2));
        const qsizetype extraLength = qsizetype(le(bytes, 28, 2));
        const qsizetype start = 30 + nameLength + extraLength;
        QCOMPARE(int(le(bytes, start, 2) >> 12), restore);

        // Damaged: an error or other bytes, never a crash. The freeze method (2) is refused.
        for (int i = 0; i < 12; ++i) {
            QByteArray flipped = bytes;
            flipped[start + 2 + (i * 7919) % (bytes.size() - start - 400)] ^= char(1 << (i % 8));
            const Reader read = [flipped](qint64 o, qint64 l) { return flipped.mid(qsizetype(o), qsizetype(l)); };
            ByteInput input(read, start, flipped.size());
            Ppmd8Decoder decoder(input, expected.size());
            std::vector<char> buffer(1 << 16);
            while (decoder.read(buffer.data(), qint64(buffer.size())) > 0) {
            }
        }
        QByteArray freeze = bytes;
        freeze[start + 1] = char((uchar(freeze[start + 1]) & 0x0F) | 0x20);
        const Reader read = [freeze](qint64 o, qint64 l) { return freeze.mid(qsizetype(o), qsizetype(l)); };
        ByteInput input(read, start, freeze.size());
        Ppmd8Decoder decoder(input, expected.size());
        char buffer[16];
        QCOMPARE(decoder.read(buffer, sizeof buffer), qint64(-1));
        QVERIFY(decoder.error().contains("not supported"));
    }

    // Quantum in CAB (method 2): our own compressor's cabinets, which 7-Zip reads to the same bytes.
    void quantum_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QStringList>("names");
        QTest::addColumn<int>("windowBits");
        QTest::newRow("2 MB window") << "text-w21.cab" << QStringList{"text.txt"} << 21;
        QTest::newRow("1 KB window") << "text-w10.cab" << QStringList{"text.txt"} << 10;
        QTest::newRow("two files in a folder") << "two-files-w16.cab" << QStringList{"text.txt", "binary.bin"} << 16;
        QTest::newRow("binary") << "binary-w15.cab" << QStringList{"binary.bin"} << 15;
    }
    void quantum()
    {
        QFETCH(QString, file);
        QFETCH(QStringList, names);
        QFETCH(int, windowBits);
        const Unpacked unpacked = unpackAll("archives/quantum/" + file);
        QVERIFY2(unpacked.listing.error.isEmpty(), qPrintable(unpacked.listing.error));
        QCOMPARE(unpacked.listing.kind, ArchiveKind::Cab);
        QCOMPARE(unpacked.listing.entries.size(), size_t(names.size()));
        QCOMPARE(unpacked.listing.entries[0].method, QStringLiteral("Quantum"));
        const PackedData &data = unpacked.listing.data[size_t(unpacked.listing.entries[0].data)];
        QCOMPARE(data.coders[0].method, PackedData::Method::CabQuantum);
        QCOMPARE(int(uchar(data.coders[0].properties[3])), windowBits);
        QVERIFY2(unpacked.errors.isEmpty(), qPrintable(unpacked.errors.values().join("; ")));
        for (const QString &name : names) {
            const QByteArray expected = test::readFile(asset("archives/quantum/" + name));
            QVERIFY(!expected.isEmpty());
            QCOMPARE(unpacked.files.value(name).size(), expected.size());
            QVERIFY(unpacked.files.value(name) == expected);
        }

        // Damaged blocks: an error or other bytes, never a crash.
        const QByteArray bytes = test::readFile(asset("archives/quantum/" + file));
        for (int i = 0; i < 40; ++i) {
            QByteArray flipped = bytes;
            const qsizetype at = 120 + (i * 7919) % (bytes.size() - 120);
            flipped[at] ^= char(1 << (i % 8));
            const ArchiveListing listing = list(flipped, file);
            const Reader read = [flipped](qint64 o, qint64 l) { return flipped.mid(qsizetype(o), qsizetype(l)); };
            unpackEntries(listing, {0}, read, flipped.size(), [](int) { return Sink([](const char *, qint64) { return true; }); },
                          [](int, const QString &) {}, std::atomic_bool(false), {});
        }
    }

    // Our XXH32 against the reference values of the xxHash project (seed 0).
    void xxh32()
    {
        const auto hash = [](const QByteArray &bytes, int piece) {
            Xxh32 h;
            for (qsizetype at = 0; at < bytes.size(); at += piece)
                h.add(bytes.constData() + at, std::min<qint64>(piece, bytes.size() - at));
            return h.value();
        };
        QCOMPARE(hash({}, 1), quint32(0x02CC5D05));
        QCOMPARE(hash("a", 1), quint32(0x550D7456));
        QCOMPARE(hash("abc", 1), quint32(0x32D153FF));
        const QByteArray long_ = QByteArray("Nobody inspects the spammish repetition").repeated(5);
        QCOMPARE(hash(long_, 7), hash(long_, 1000));
        QCOMPARE(hash(long_, 16), hash(long_, 1));
        QCOMPARE(hash("Nobody inspects the spammish repetition", 5), quint32(0xE2293B2F));
    }

    // Our XXH64 against the reference values of the xxHash project (seed 0).
    void xxh64()
    {
        const auto hash = [](const QByteArray &bytes, int piece) {
            Xxh64 h;
            for (qsizetype at = 0; at < bytes.size(); at += piece)
                h.add(bytes.constData() + at, std::min<qint64>(piece, bytes.size() - at));
            return h.value();
        };
        QCOMPARE(hash({}, 1), quint64(0xEF46DB3751D8E999ull));
        QCOMPARE(hash("a", 1), quint64(0xD24EC4F1A98C6E5Bull));
        QCOMPARE(hash("abc", 1), quint64(0x44BC2CF5AD770999ull));
        const QByteArray long_ = QByteArray("Nobody inspects the spammish repetition").repeated(5);
        QCOMPARE(hash(long_, 7), hash(long_, 1000));
        QCOMPARE(hash(long_, 32), hash(long_, 1));
    }

    // Step 3: every file of every sample unpacks with our own decoders, to its listed size and
    // its CRC where the archive has one; what cannot be unpacked says why.
    void everyFileUnpacks_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QStringList>("refused"); // files that must give an error
        const QStringList none;
        for (const char *name : {"mixed.zip", "savegame.json", "sfx.exe", "zip64.zip", "signed-zip.exe", "legacy-cp437.zip", "bundle.tar",
                                 "gnu.tar", "bundle.tar.gz", "stored.tar.gz", "members.tar.gz", "bundle.tar.xz", "bundle.tar.bz2",
                                 "report.gz", "report.txt.bz2", "content.bin.xz", "content-x86.bin.xz", "content-two-streams.bin.xz",
                                 "content.bin.bz2", "content-two-streams.bin.bz2", "solid.7z", "7z-sfx.exe", "iexpress.exe",
                                 "burn.exe", "storage.ole", "msi/mszip.cab", "rar-sfx.exe"})
            QTest::newRow(name) << QStringLiteral("archives/") + name << none;
        for (const char *name : {"zlib.exe", "zlib-ansi.exe", "zlib-solid.exe", "classic.exe", "classic-ansi.exe", "lzma.exe",
                                 "lzma-solid.exe", "bzip2.exe", "bzip2-solid.exe", "lz4.exe", "lz4-solid.exe"})
            if (!nsisSampleMissing(QStringLiteral("archives/nsis/") + name))
                QTest::newRow(name) << QStringLiteral("archives/nsis/") + name << none;
        for (const char *name : {"archive4.rar", "archive5.rar", "setup.cab"})
            QTest::newRow(name) << QStringLiteral("binary-formats/") + name << none;
        for (const char *name : {"lzh/sample.lzh", "arj/sample.arj", "lzh/sfx.exe", "arj/sfx.exe", "iso/plain.iso", "iso/joliet.iso", "iso/rockridge.iso",
                                 "iso/udf.iso", "iso/udf-only.iso", "iso/udf250-metadata.iso", "iso/udf201-vat.iso", "zstd/content.bin.zst", "zstd/content-19.bin.zst",
                                 "zstd/content-blocks.bin.zst", "zstd/content-window.bin.zst", "zstd/content-stream.bin.zst", "zstd/pattern.bin.zst",
                                 "zstd/random.bin.zst", "zstd/bundle.tar.zst", "lz4/content.bin.lz4", "lz4/content-frames.bin.lz4",
                                 "lz4/content-legacy.bin.lz4", "lz4/bundle.tar.lz4", "lzh/old-methods.lzh", "quantum/text-w21.cab",
                                 "quantum/two-files-w16.cab"})
            QTest::newRow(name) << QStringLiteral("archives/") + name << none;
        QTest::newRow("encrypted zip") << "archives/encrypted.zip" << QStringList{paths(listFile("archives/encrypted.zip"))};
        QTest::newRow("7z methods") << "archives/methods.7z" << QStringList{"secret.txt"};
        const QString extern_ = "[ProgramFilesFolder]/wplus Sample/extern.dat";
        QTest::newRow("msi") << "archives/msi/sample.msi" << QStringList{extern_};
        QTest::newRow("msi in a program") << "archives/msi-in-exe.exe" << QStringList{extern_};
        for (const char *name : {"msi/lzx.cab", "msi/lzx15.cab", "msi/lzx18.cab"})
            QTest::newRow(name) << QStringLiteral("archives/") + name << none;
        QTest::newRow("ppmd") << "archives/ppmd.7z" << none;
        QTest::newRow("deflate64") << "archives/deflate64.7z" << QStringList{"first.txt", "second.txt"};
    }
    void everyFileUnpacks()
    {
        QFETCH(QString, file);
        QFETCH(QStringList, refused);
        const Unpacked unpacked = unpackAll(file);
        QVERIFY2(unpacked.listing.error.isEmpty(), qPrintable(unpacked.listing.error));
        int files = 0;
        for (const ArchiveEntry &entry : unpacked.listing.entries) {
            if (entry.directory)
                continue;
            ++files;
            if (refused.contains(entry.path) || !entry.link.isEmpty()) { // a link has no content
                QVERIFY2(unpacked.errors.contains(entry.path), qPrintable(entry.path));
                QVERIFY(!whyNotUnpacked(unpacked.listing, int(&entry - unpacked.listing.entries.data())).isEmpty());
                continue;
            }
            QVERIFY2(!unpacked.errors.contains(entry.path), qPrintable(entry.path + ": " + unpacked.errors.value(entry.path)));
            QVERIFY2(unpacked.files.contains(entry.path), qPrintable(entry.path));
            if (entry.size >= 0)
                QCOMPARE(unpacked.files.value(entry.path).size(), qsizetype(entry.size));
        }
        QVERIFY(files > 0);
    }

    // What the files unpack to, compared with what the generators put in.
    void unpackedContent()
    {
        const Unpacked zip = unpackAll("archives/mixed.zip");
        QCOMPARE(zip.files.value("readme.txt"), QByteArray("stored text\n"));
        QCOMPARE(zip.files.value(QString::fromUtf8("Größe ä.txt")), QByteArray("umlaut\n"));
        QVERIFY(find(zip.listing, "docs/manual.txt")->hasCrc);
        QCOMPARE(unpackAll("archives/sfx.exe").files.value("inside.txt"), QByteArray("sfx\n"));
        QCOMPARE(unpackAll("archives/savegame.json").files.value("SaveData.json"), QByteArray("{\"level\": 3}\n"));

        // TAR, plain and in GZIP/XZ/BZIP2: the same files.
        const Unpacked tar = unpackAll("archives/bundle.tar");
        QCOMPARE(tar.files.value(QString::fromUtf8("project/übersicht.md")), QString::fromUtf8("# Übersicht\n").toUtf8());
        QCOMPARE(tar.files.value("project/notes.txt").size(), qsizetype(5000));
        QVERIFY(!tar.files.contains("project/latest")); // a link: no content
        for (const char *name : {"archives/bundle.tar.gz", "archives/bundle.tar.xz", "archives/bundle.tar.bz2", "archives/gnu.tar"})
            QCOMPARE(unpackAll(name).files.value("project/notes.txt"), tar.files.value("project/notes.txt"));

        QCOMPARE(unpackAll("archives/report.gz").files.value("report.txt"), QByteArray("short report\n"));
        QCOMPARE(unpackAll("archives/report.txt.bz2").files.value("report.txt"), QByteArray("short report\n").repeated(3));
        const QByteArray content = test::readFile(asset("archives/content.bin"));
        for (const char *name : {"archives/content.bin.xz", "archives/content-x86.bin.xz", "archives/content-two-streams.bin.xz",
                                 "archives/content.bin.bz2", "archives/content-two-streams.bin.bz2"}) {
            const Unpacked single = unpackAll(name);
            QVERIFY2(single.files.value(single.listing.entries.at(0).path) == content, name);
        }

        // 7z: solid (one stream for all), one file per method.
        const Unpacked solid = unpackAll("archives/solid.7z");
        const QByteArray csv("name;value\nalpha;1\nbeta;2\n");
        QCOMPARE(solid.files.value(QString::fromUtf8("data/Übersicht.csv")), csv);
        QCOMPARE(solid.files.value("empty.txt"), QByteArray());
        QVERIFY(find(solid.listing, "notes.txt")->hasCrc);
        const Unpacked methods = unpackAll("archives/methods.7z");
        QCOMPARE(methods.files.value("stored.txt"), csv);
        QCOMPARE(methods.files.value("lzma.txt"), solid.files.value("docs/readme.txt"));
        QCOMPARE(methods.files.value("deflate.txt"), solid.files.value("notes.txt"));
        QCOMPARE(methods.files.value("bzip2.txt"), solid.files.value("notes.txt"));
        QVERIFY2(methods.errors.value("secret.txt").contains("password"), qPrintable(methods.errors.value("secret.txt")));
        QCOMPARE(unpackAll("archives/7z-sfx.exe").files, solid.files);

        // CAB: stored, MSZIP (blocks that refer to the ones before) and LZX (windows of 2^21, 2^18
        // and 2^15 bytes, the x86 call translation, matches across blocks).
        QCOMPARE(unpackAll("archives/iexpress.exe").files.value("driver.inf"), QByteArray("[Version]\n"));
        const Unpacked burn = unpackAll("archives/burn.exe");
        QCOMPARE(burn.files.value(burn.listing.entries[1].path), QByteArray("user interface"));
        const Unpacked mszip = unpackAll("archives/msi/mszip.cab");
        QVERIFY(mszip.files.value("first.txt") == msiContent("first", 100000));
        QVERIFY(mszip.files.value("second.txt") == msiContent("second", 50000));
        const Unpacked lzx = unpackAll("archives/msi/lzx.cab");
        QVERIFY(lzx.files.value("first.txt") == msiContent("first", 100000));
        QVERIFY(lzx.files.value("second.txt") == msiContent("second", 50000));
        for (const char *name : {"archives/msi/lzx15.cab", "archives/msi/lzx18.cab"}) {
            const Unpacked cab = unpackAll(name);
            QVERIFY2(cab.errors.isEmpty(), qPrintable(cab.errors.values().join('\n')));
            QVERIFY2(cab.files.value("code.bin") == x86Like(150000), name);
            QVERIFY2(cab.files.value("noise.bin") == lcgBytes(77, 70000), name);
            QVERIFY2(cab.files.value("text.txt") == msiContent("text", 40000), name);
        }
        // A damaged LZX block: an error, no crash.
        QByteArray damagedCab = test::readFile(asset("archives/msi/lzx15.cab"));
        for (qsizetype i = 200; i < damagedCab.size(); i += 501)
            damagedCab[i] = char(damagedCab[i] ^ 0x21);
        const ArchiveListing damagedListing = list(damagedCab);
        const Reader readDamaged = [damagedCab](qint64 o, qint64 l) { return damagedCab.mid(qsizetype(o), qsizetype(l)); };
        for (int i = 0; i < int(damagedListing.entries.size()); ++i) {
            QString error;
            unpackEntry(damagedListing, i, readDamaged, damagedCab.size(), error);
        }
        // Deflate64 (7z) stays with the other programs: named.
        QVERIFY2(unpackAll("archives/deflate64.7z").errors.value("first.txt").contains("Deflate64"),
                 qPrintable(unpackAll("archives/deflate64.7z").errors.value("first.txt")));

        // MSI: the files of the cabinet stream; one outside the package.
        const Unpacked msi = unpackAll("archives/msi/sample.msi");
        QCOMPARE(msi.files.value("[ProgramFilesFolder]/wplus Sample/app.exe"), msiContent("app.exe", 1024));
        QCOMPARE(msi.files.value(QString::fromUtf8("[ProgramFilesFolder]/wplus Sample/Docs/Übersicht.txt")), msiContent("overview", 300));
        QCOMPARE(msi.files.value("[AppDataFolder]/wplus Sample/settings.json"), msiContent("settings.json", 18));
        QVERIFY(msi.errors.value("[ProgramFilesFolder]/wplus Sample/extern.dat").contains("beside"));
        QCOMPARE(unpackAll("archives/msi-in-exe.exe").files, msi.files);

        // OLE streams, also in the mini stream.
        const Unpacked ole = unpackAll("archives/storage.ole");
        QCOMPARE(ole.files.value("Storage1/inner.txt"), QByteArray("inside a storage\n"));
        QCOMPARE(ole.files.value(QString::fromUtf8("␅SummaryInformation")), QByteArray("summary ").repeated(12));

        // NSIS: what make_nsis_samples.py put in, stored and packed, solid or not.
        const QByteArray manual = [] {
            QByteArray out;
            for (int i = 0; i < 400; ++i)
                out += "line " + QByteArray::number(i) + " of the manual, alpha beta gamma\r\n";
            return out;
        }();
        // LZ4 over many chunks that copy from the ones before (make_nsis_samples.py's big_content).
        const Unpacked big = unpackAll("archives/nsis/lz4-big-solid.exe");
        QVERIFY2(big.errors.isEmpty(), qPrintable(big.errors.values().join('\n')));
        QVERIFY(big.files.value("$INSTDIR/big.bin") == msiContent("big", 300000) + lcgBytes(9, 100000) + msiContent("big", 300000));
        for (const char *name : {"zlib.exe", "zlib-solid.exe", "classic-ansi.exe", "lzma.exe", "lzma-solid.exe", "bzip2.exe", "bzip2-solid.exe", "lz4.exe", "lz4-solid.exe"}) {
            if (nsisSampleMissing(QStringLiteral("archives/nsis/") + name))
                continue;
            const Unpacked nsis = unpackAll(QStringLiteral("archives/nsis/") + name);
            QCOMPARE(nsis.files.value("$INSTDIR/readme.txt"), QByteArray("w+ sample installer\r\n"));
            QVERIFY2(nsis.files.value(QString::fromUtf8("$INSTDIR/docs/Übersicht/manual.txt")) == manual, name);
            QCOMPARE(nsis.files.value("$APPDATA/wplus-sample/settings.json"), QByteArray("{\"theme\": \"dark\"}\n"));
        }

        // RAR: stored files we copy.
        QCOMPARE(unpackAll("binary-formats/archive5.rar").files.value("hello.txt").size(), qsizetype(5));
    }

    // Damaged data: an error, never a crash or wrong content passed as right.
    void damagedDataIsReported()
    {
        QByteArray zip = test::readFile(asset("archives/mixed.zip"));
        const ArchiveListing listing = list(zip);
        const ArchiveEntry *manual = find(listing, "docs/manual.txt");
        const int index = int(manual - listing.entries.data());
        zip[qsizetype(manual->offset + 30 + 15 + 40)] = char(zip[qsizetype(manual->offset + 30 + 15 + 40)] ^ 0x10);
        const Reader read = [zip](qint64 offset, qint64 length) { return zip.mid(qsizetype(offset), qsizetype(length)); };
        QString error;
        QVERIFY(unpackEntry(listing, index, read, zip.size(), error).isEmpty());
        QVERIFY(!error.isEmpty());
        // A file that is too large for a byte array.
        const QByteArray good = test::readFile(asset("archives/mixed.zip"));
        const Reader readGood = [good](qint64 offset, qint64 length) { return good.mid(qsizetype(offset), qsizetype(length)); };
        QVERIFY(unpackEntry(listing, index, readGood, good.size(), error, 100).isEmpty());
        QVERIFY(!error.isEmpty());
        QCOMPARE(unpackEntry(listing, index, readGood, good.size(), error).size(), qsizetype(20000));
        QVERIFY(error.isEmpty());
        // A folder has no content.
        QVERIFY(!whyNotUnpacked(listing, int(find(listing, "docs") - listing.entries.data())).isEmpty());
    }

    // Opt-in: lists real programs (WPLUS_TEST_PROGRAMS: paths separated by ';'), read through a
    // file like the editor does, and prints a summary.
    void realPrograms()
    {
        const QStringList files = qEnvironmentVariable("WPLUS_TEST_PROGRAMS").split(';', Qt::SkipEmptyParts);
        if (files.isEmpty())
            QSKIP("WPLUS_TEST_PROGRAMS is not set");
        for (const QString &path : files) {
            QFile file(path);
            QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(path));
            QMutex mutex;
            const Reader read = [&](qint64 offset, qint64 length) {
                QMutexLocker lock(&mutex);
                file.seek(offset);
                return file.read(length);
            };
            QElapsedTimer timer;
            timer.start();
            const std::atomic_bool cancelled{false};
            ArchiveKind kind = detectArchive(read(0, 512));
            if (kind == ArchiveKind::None)
                kind = ArchiveKind::Program;
            const ArchiveListing listing = listArchive(kind, path, file.size(), read, cancelled);
            qInfo("%s: %s, %d entries, %lld ms, error '%s'", qPrintable(path), qPrintable(kindName(listing.kind)),
                  int(listing.entries.size()), timer.elapsed(), qPrintable(listing.error));
            for (size_t i = 0; i < listing.entries.size(); ++i)
                if (i < 15 || i + 5 >= listing.entries.size()) {
                    const ArchiveEntry &e = listing.entries[i];
                    qInfo("  %s  size %lld packed %lld %s %s at %lld", qPrintable(e.path), e.size, e.packedSize, qPrintable(e.method),
                          qPrintable(e.modified.toString(Qt::ISODate)), e.offset);
                }
            QVERIFY(listing.error.isEmpty());
        }
    }

    // Our Deflate decoder against Python's zlib: every byte, long matches, far distances,
    // checked by the GZIP checksum and compared with the original.
    void inflateDecodesWhatZlibWrote()
    {
        const QByteArray file = test::readFile(asset("archives/pattern.bin.gz"));
        const Reader read = [file](qint64 offset, qint64 length) { return file.mid(qsizetype(offset), qsizetype(length)); };
        GzipStream gzip(read, file.size());
        QVERIFY(gzip.open());
        QCOMPARE(gzip.name(), QStringLiteral("pattern.bin"));
        QByteArray out;
        char buffer[777]; // an odd size: matches cross the reads
        for (qint64 got; (got = gzip.read(buffer, sizeof buffer)) > 0;)
            out.append(buffer, qsizetype(got));
        QVERIFY2(gzip.error().isEmpty(), qPrintable(gzip.error()));
        QByteArray all;
        for (int i = 0; i < 256; ++i)
            all += char(i);
        QVERIFY(out.startsWith(all.repeated(64)));
        QVERIFY(out.endsWith(all.repeated(64)));
        QCOMPARE(out.size(), qsizetype(256 * 64 * 2 + 40000));
        // Damaged data: an error, no crash.
        QByteArray broken = file;
        for (qsizetype i = 40; i < broken.size() - 8; i += 7)
            broken[i] = char(broken[i] ^ 0x5A);
        GzipStream bad([broken](qint64 o, qint64 l) { return broken.mid(qsizetype(o), qsizetype(l)); }, broken.size());
        QVERIFY(bad.open());
        qint64 got = 0;
        while ((got = bad.read(buffer, sizeof buffer)) > 0) {
        }
        QCOMPARE(got, qint64(-1));
        QVERIFY(!bad.error().isEmpty());
    }

    // In the window: the panel appears for an archive (a ZIP named .json too), lists its files
    // as a tree, a click shows the entry's header in the hex view; a text file hides it.
    void panelInTheWindow()
    {
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(1200, 800);
        m_window->show();
        // A new window shows no side panels at all: they come when wanted or needed.
        for (QDockWidget *any : m_window->findChildren<QDockWidget *>())
            QVERIFY2(any->isHidden(), qPrintable(any->objectName()));
        const QByteArray zip = test::readFile(asset("archives/mixed.zip"));
        m_window->openFiles({test::writeFile(*m_dir, "mixed.zip", zip)});
        QDockWidget *dock = nullptr;
        QTRY_VERIFY((dock = m_window->findChild<QDockWidget *>("archiveContents")) && dock->isVisible());
        auto *tree = dock->findChild<QTreeView *>("archiveTree");
        auto *summary = dock->findChild<QLabel *>("archiveSummary");
        QTRY_VERIFY(summary->text().startsWith(QLatin1String("ZIP")));
        QVERIFY2(summary->text().contains(QLatin1String("4 file")) && summary->text().contains(QLatin1String("3 folder")),
                 qPrintable(summary->text()));
        // Folders first, sorted by name: docs, src, then the files.
        QAbstractItemModel *model = tree->model();
        QCOMPARE(model->index(0, 0).data().toString(), QStringLiteral("docs"));
        QCOMPARE(model->index(1, 0).data().toString(), QStringLiteral("src"));
        QCOMPARE(model->rowCount(model->index(1, 0)), 1); // "main", only seen in a path
        QModelIndex manual = model->index(0, 0, model->index(0, 0));
        QCOMPARE(manual.data().toString(), QStringLiteral("manual.txt"));
        // A click: the hex view shows the entry's local header.
        tree->expand(model->index(0, 0));
        tree->scrollTo(manual);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualRect(manual).center());
        DocumentPage *page = m_window->currentPage();
        QCOMPARE(page->editor()->document()->read(page->hex()->caretPosition(), 4), QByteArray("PK\x03\x04"));
        QVERIFY(page->hex()->caretPosition() > 0);

        // A text file: no archive, no panel.
        m_window->openFiles({test::writeFile(*m_dir, "notes.txt", "just text\n")});
        QTRY_VERIFY(dock->isHidden());
        // A save game that is a ZIP under another name.
        m_window->openFiles({test::writeFile(*m_dir, "slot.json", test::readFile(asset("archives/savegame.json")))});
        QTRY_VERIFY(dock->isVisible() && summary->text().contains(QLatin1String("1 file")));
        QCOMPARE(tree->model()->index(0, 0).data().toString(), QStringLiteral("SaveData.json"));
        // Switched off in View > Tool Windows, with the other panels.
        auto *toggle = m_window->findChild<QAction *>("plugin:org.wplus.archives:archiveContents");
        QVERIFY(toggle && toggle->isChecked());
        bool inView = false;
        for (QObject *owner : toggle->associatedObjects())
            if (auto *menu = qobject_cast<QMenu *>(owner))
                inView |= menu->objectName() == QLatin1String("toolWindowsMenu");
        QVERIFY(inView);
        toggle->trigger();
        QVERIFY(dock->isHidden());
        toggle->trigger();
        QTRY_VERIFY(dock->isVisible());

        // Programs: shown only when they carry archives.
        m_window->openFiles({test::writeFile(*m_dir, "setup.exe", test::readFile(asset("archives/burn.exe")))});
        QTRY_VERIFY(dock->isVisible() && summary->text().contains(QLatin1String("2 file")));
        m_window->openFiles({test::writeFile(*m_dir, "tool.exe", test::readFile(asset("archives/plain.exe")))});
        QTRY_VERIFY(dock->isHidden());
    }

    // Step 3 in the window: the context menu opens a file read-only in a tab (also a file of a
    // solid 7z), extracts files with their paths, shows information; a double click opens.
    void openExtractAndInformation()
    {
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(1200, 800);
        m_window->show();
        ArchivesPlugin *plugin = nullptr;
        for (Plugin *p : m_window->plugins()->activePlugins())
            if (auto *archives = dynamic_cast<ArchivesPlugin *>(p))
                plugin = archives;
        QVERIFY(plugin);
        m_window->openFiles({test::writeFile(*m_dir, "mixed.zip", test::readFile(asset("archives/mixed.zip")))});
        QTRY_VERIFY(plugin->panel() && plugin->panel()->model()->listing() && !plugin->isListing());
        ArchivePanel *panel = plugin->panel();
        QTreeView *tree = panel->view();
        QAbstractItemModel *model = tree->model();
        const QModelIndex docs = model->index(0, 0);
        tree->expand(docs);
        const QModelIndex manual = model->index(0, 0, docs);
        QCOMPARE(manual.data().toString(), QStringLiteral("manual.txt"));

        // Open from the context menu: a new read-only tab with the content.
        tree->setCurrentIndex(manual);
        QMenu menu;
        panel->fillContextMenu(&menu);
        QAction *open = menu.findChild<QAction *>("archiveOpen");
        QVERIFY(open && open->isEnabled());
        QVERIFY(menu.findChild<QAction *>("archiveInformation")->isEnabled());
        QVERIFY(menu.findChild<QAction *>("archiveShowHeader")->isEnabled());
        open->trigger();
        QTRY_COMPARE(m_window->currentEditor()->document()->filePath().section('/', -1), QStringLiteral("manual.txt"));
        QTRY_VERIFY(!plugin->isUnpacking());
        Document *opened = m_window->currentEditor()->document();
        QVERIFY(opened->isReadOnly());
        QCOMPARE(opened->size(), qint64(20000));

        // Back to the archive; extract the folder "docs" with its path, and all files.
        m_window->openFiles({m_dir->filePath("mixed.zip")});
        QTRY_VERIFY(plugin->panel()->model()->listing() && !plugin->isListing());
        const QString target = m_dir->filePath("out");
        QList<int> docsEntries;
        for (int i = 0; i < int(plugin->panel()->model()->listing()->entries.size()); ++i)
            if (plugin->panel()->model()->listing()->entries[size_t(i)].path.startsWith("docs"))
                docsEntries << i;
        plugin->extractEntries(docsEntries, {}, target);
        QTRY_VERIFY(!plugin->isUnpacking());
        QCOMPARE(QFileInfo(target + "/docs/manual.txt").size(), qint64(20000));
        QVERIFY2(panel->message().contains("extracted"), qPrintable(panel->message()));
        // The modification time from the archive.
        QCOMPARE(QFileInfo(target + "/docs/manual.txt").lastModified(), find(*plugin->panel()->model()->listing(), "docs/manual.txt")->modified);
        // Below a base folder: without it.
        plugin->extractEntries(docsEntries, "docs", target + "/flat");
        QTRY_VERIFY(!plugin->isUnpacking());
        QVERIFY(QFileInfo::exists(target + "/flat/manual.txt"));

        // A solid 7z: a file in the middle of the stream; a double click opens it.
        m_window->openFiles({test::writeFile(*m_dir, "solid.7z", test::readFile(asset("archives/solid.7z")))});
        QTRY_VERIFY(plugin->panel()->model()->listing() && plugin->panel()->model()->listing()->kind == ArchiveKind::SevenZip
                    && !plugin->isListing());
        QModelIndex data;
        for (int row = 0; row < model->rowCount(); ++row)
            if (model->index(row, 0).data().toString() == "data")
                data = model->index(row, 0);
        tree->expand(data);
        const QModelIndex csv = model->index(0, 0, data);
        tree->setCurrentIndex(csv);
        emit tree->activated(csv);
        QTRY_COMPARE(m_window->currentEditor()->document()->filePath().section('/', -1), QString::fromUtf8("Übersicht.csv"));
        QTRY_VERIFY(!plugin->isUnpacking());
        QCOMPARE(m_window->currentEditor()->document()->read(0, 10), QByteArray("name;value"));

        // Information: a dialog with the entry's and the archive's facts.
        m_window->openFiles({m_dir->filePath("mixed.zip")});
        QTRY_VERIFY(plugin->panel()->model()->listing() && plugin->panel()->model()->listing()->kind == ArchiveKind::Zip
                    && !plugin->isListing());
        const ArchiveListing *zip = plugin->panel()->model()->listing();
        plugin->showInformation(int(find(*zip, "docs/manual.txt") - zip->entries.data()), "docs/manual.txt");
        QDialog *info = nullptr;
        QTRY_VERIFY((info = m_window->findChild<QDialog *>("archiveInformation")) && info->isVisible());
        QStringList texts;
        for (QLabel *label : info->findChildren<QLabel *>())
            texts << label->text();
        const QString all = texts.join('\n');
        QVERIFY2(all.contains("docs/manual.txt") && all.contains("Deflate") && all.contains("saved") && all.contains("ZIP")
                     && all.contains(QLocale().toString(20000) + " bytes"),
                 qPrintable(all));
        info->close();
    }

    // The Information rows: sizes, compression, solid data, CRC, why a file cannot be opened.
    void informationRows()
    {
        const auto value = [](const std::vector<InfoRow> &rows, const QString &label) {
            for (const InfoRow &row : rows)
                if (row.label == label)
                    return row.value;
            return QString("<missing>");
        };
        const ArchiveListing zip = listFile("archives/mixed.zip");
        const int manual = int(find(zip, "docs/manual.txt") - zip.entries.data());
        const std::vector<InfoRow> rows = entryInformation(zip, manual, {}, {});
        QCOMPARE(value(rows, "Name"), QStringLiteral("manual.txt"));
        QVERIFY(value(rows, "Compression").contains("saved"));
        QCOMPARE(value(rows, "CRC-32").size(), 8);
        QCOMPARE(value(rows, "Can be opened"), QStringLiteral("Yes"));
        const std::vector<InfoRow> folder = entryInformation(zip, -1, "src", {}); // only seen in paths
        QVERIFY(value(folder, "Contains").startsWith("1 file"));
        const std::vector<InfoRow> archive = archiveInformation(zip, {"mixed.zip", 1000});
        QCOMPARE(value(archive, "Format"), QStringLiteral("ZIP"));
        QVERIFY2(value(archive, "Contains").startsWith("4 file") && value(archive, "Contains").contains("3 folder"), qPrintable(value(archive, "Contains")));
        // Solid: packed together with the other files.
        const ArchiveListing solid = listFile("archives/solid.7z");
        const std::vector<InfoRow> solidRows = entryInformation(solid, 1, {}, {});
        QVERIFY2(value(solidRows, "Packed size").contains("together"), qPrintable(value(solidRows, "Packed size")));
        QVERIFY(value(solidRows, "Solid").startsWith("Yes"));
        // Not ours to unpack: why, and that 7-Zip could.
        const ArchiveListing deflate64 = listFile("archives/deflate64.7z");
        QVERIFY(value(entryInformation(deflate64, 0, {}, {}), "Can be opened").contains("7-Zip"));
        QVERIFY2(value(entryInformation(deflate64, 0, {}, {{ToolKind::Unar, "unar"}}), "Can be opened").startsWith("With The Unarchiver"),
                 qPrintable(value(entryInformation(deflate64, 0, {}, {{ToolKind::Unar, "unar"}}), "Can be opened")));
        QCOMPARE(safeRelativePath("../a/./b:c/CON.txt/x?. "), QStringLiteral("a/b_c/_CON.txt/x_"));
    }

    // The oldest LHA/LArc methods: -lh1- (adaptive Huffman; the noise rebuilds its tree), -lzs-,
    // -lz5- (window filled with patterns), matches into the window's starting content. Our decoders
    // were also checked against the archives of lhasa's tests (LHarc 1.13, LArc 3.33, LHA on Amiga,
    // OS/2, OS-9, MorphOS, MacLHA), which are not part of the repository.
    void lzhOldMethods()
    {
        QByteArray lz5 = QByteArray(13, '=') + QByteArray(100, '\0');
        for (int i = 40; i < 90; ++i)
            lz5 += char(i);
        checkSample("archives/lzh/old-methods.lzh",
                    {{"lh1.txt", "lh1", QByteArray(70, ' ') + msiContent("lh1", 60000)},
                     {"lh1-noise.bin", "lh1", noise(80000, 21)},
                     {"old/lh1-level2.txt", "lh1", msiContent("level2", 9000)},
                     {"lzs.txt", "lzs", QByteArray(40, ' ') + msiContent("lzs", 30000)},
                     {"lz5.txt", "lz5", lz5 + msiContent("lz5", 30000)},
                     {"lz5-noise.bin", "lz5", noise(9000, 22)},
                     {"lz4.txt", "lz4", msiContent("lz4", 500)}},
                    {}, ArchiveKind::Lzh);
        // Damaged data: an error (the CRC-16 or the decoder), never a crash or a hang.
        const QByteArray bytes = test::readFile(asset("archives/lzh/old-methods.lzh"));
        const ArchiveListing good = list(bytes);
        for (int e = 0; e < 6; ++e) {
            const PackedData &data = good.data[size_t(good.entries[size_t(e)].data)];
            for (int i = 1; i < 8; ++i) {
                QByteArray broken = bytes;
                const qsizetype at = qsizetype(data.offset + data.size * i / 8);
                broken[at] = char(broken[at] ^ (1 << i));
                const Reader read = [broken](qint64 o, qint64 l) { return broken.mid(qsizetype(o), qsizetype(l)); };
                QString error;
                unpackEntry(good, e, read, broken.size(), error);
                QVERIFY2(!error.isEmpty(), qPrintable(good.entries[size_t(e)].path));
            }
        }
    }

    // LZH (header levels 0 to 2; stored, -lh4- to -lh7-) and ARJ (stored, methods 1 and 4),
    // written by make_lzh_arj_iso_samples.py (checked with 7-Zip): our own decoders.
    void lzhAndArj()
    {
        checkSample("archives/lzh/sample.lzh",
                    {{"level0.txt", "lh5", msiContent("level0", 9000)},
                     {"docs/level1.txt", "lh6", msiContent("level1", 20000)},
                     {"stored.bin", "lh0", noise(1500, 3)},
                     {"docs/sub/lh7.txt", "lh7", msiContent("lh7", 70000)},
                     {"noise.bin", "lh5", noise(5000, 11)},
                     {"lh4.txt", "lh4", msiContent("lh4", 3000)}},
                    {"docs/sub"}, ArchiveKind::Lzh);
        checkSample("archives/arj/sample.arj",
                    {{"docs/stored.txt", "Store", msiContent("stored", 700)},
                     {"docs/method1.txt", "ARJ 1", msiContent("method1", 40000)},
                     {"method4.txt", "ARJ 4", msiContent("method4", 30000)},
                     {"noise.bin", "ARJ 1", noise(4000, 5)}},
                    {"docs"}, ArchiveKind::Arj);
        const ArchiveListing lzh = listFile("archives/lzh/sample.lzh");
        QCOMPARE(lzh.entries[0].modified, QDateTime(QDate(2024, 5, 17), QTime(13, 45, 30))); // DOS time, level 0
        QCOMPARE(lzh.entries[2].modified, QDateTime::fromSecsSinceEpoch(1700000001)); // the Windows time beats the Unix time
        QVERIFY(lzh.entries[0].hasCrc && lzh.entries[0].crc16);
        const std::vector<InfoRow> rows = entryInformation(lzh, 0, {}, {});
        QVERIFY(std::any_of(rows.begin(), rows.end(), [](const InfoRow &r) { return r.label == "CRC-16"; }));
        // A damaged byte in the compressed data: the CRC-16 tells.
        QByteArray bytes = test::readFile(asset("archives/lzh/sample.lzh"));
        const ArchiveListing good = list(bytes);
        const PackedData &data = good.data[size_t(good.entries[0].data)];
        bytes[qsizetype(data.offset + data.size / 2)] = char(bytes[qsizetype(data.offset + data.size / 2)] ^ 0x10);
        const Reader read = [bytes](qint64 offset, qint64 length) { return bytes.mid(qsizetype(offset), qsizetype(length)); };
        QString error;
        unpackEntry(good, 0, read, bytes.size(), error);
        QVERIFY(!error.isEmpty());
        QCOMPARE(detectArchive(QByteArray("\x60\xEA\x05\x00", 4)), ArchiveKind::None); // too short for an ARJ header

        // Self-extractors: a DOS program (decoys in its code are skipped) and a Windows one.
        for (const auto &[sfx, archive, kind] : {std::tuple{"archives/lzh/sfx.exe", "archives/lzh/sample.lzh", ArchiveKind::Lzh},
                                                 std::tuple{"archives/arj/sfx.exe", "archives/arj/sample.arj", ArchiveKind::Arj}}) {
            const Unpacked inside = unpackAll(sfx);
            QCOMPARE(inside.listing.kind, kind);
            QVERIFY2(inside.listing.note.contains("Inside the program"), qPrintable(inside.listing.note));
            QVERIFY(inside.errors.isEmpty());
            QCOMPARE(inside.files, unpackAll(archive).files);
        }
    }

    // ISO 9660 (short names, Joliet, Rock Ridge with a link, a file in two extents) and UDF
    // (IMAPI2: with ISO 9660 and Joliet beside it, and alone).
    void discImages()
    {
        const QByteArray big = msiContent("big", 2 * 2048 + 1000);
        const Expected joliet{{"readme.txt", "Store", msiContent("readme", 300)},
                              {"Größe ä.txt", "Store", msiContent("umlaut", 50)},
                              {"empty.txt", "Store", {}},
                              {"docs/Long file name with spaces.markdown", "Store", msiContent("long", 5000)},
                              {"docs/sub/deep.bin", "Store", noise(3000, 7)},
                              {"big.bin", "Store", big}};
        checkSample("archives/iso/joliet.iso", joliet, {"docs", "docs/sub"}, ArchiveKind::Iso);
        checkSample("archives/iso/rockridge.iso", joliet, {"docs", "docs/sub"}, ArchiveKind::Iso);
        checkSample("archives/iso/plain.iso",
                    {{"README.TXT", "Store", msiContent("readme", 300)},
                     {"GR_SSE _.TXT", "Store", msiContent("umlaut", 50)},
                     {"DOCS/LONG FIL.MAR", "Store", msiContent("long", 5000)},
                     {"BIG.BIN", "Store", big}},
                    {"DOCS", "DOCS/SUB"}, ArchiveKind::Iso);
        const ArchiveListing rr = listFile("archives/iso/rockridge.iso");
        const auto link = std::find_if(rr.entries.begin(), rr.entries.end(), [](const ArchiveEntry &e) { return e.path == "link-to-readme"; });
        QVERIFY(link != rr.entries.end());
        QCOMPARE(link->link, QStringLiteral("../readme.txt"));
        QCOMPARE(rr.entries.front().modified, QDateTime::fromSecsSinceEpoch(1700000060)); // Rock Ridge's TF time
        const Expected udf{{"readme.txt", "Store", msiContent("readme", 300)},
                           {"Größe ä.txt", "Store", msiContent("umlaut", 50)},
                           {"empty.txt", "Store", {}},
                           {"sources/install.wim", "Store", msiContent("wim", 300000)},
                           {"sources/sub folder/deep.bin", "Store", noise(3000, 7)},
                           {"boot/fonts/font.ttf", "Store", msiContent("font", 10000)}};
        checkSample("archives/iso/udf.iso", udf, {"sources", "sources/sub folder", "boot", "boot/fonts"}, ArchiveKind::Iso);
        checkSample("archives/iso/udf-only.iso", udf, {"sources", "sources/sub folder", "boot", "boot/fonts"}, ArchiveKind::Iso);
        // Mapped partitions: UDF 2.50's metadata partition (the metadata file in one piece, read
        // by 7-Zip too, and in two), UDF 2.01's virtual partition (VAT); 80 small files embedded
        // in their entries, their folder's descriptors over several blocks.
        Expected mapped = udf;
        for (int k = 0; k < 80; ++k)
            mapped.push_back({QString("many/file %1.txt").arg(k, 2, 10, QChar('0')), "Store",
                              msiContent(QString("many%1").arg(k).toLatin1(), 30 + k * 7)});
        const QStringList mappedFolders{"sources", "sources/sub folder", "boot", "boot/fonts", "many"};
        for (const char *name : {"archives/iso/udf250-metadata.iso", "archives/iso/udf250-split.iso", "archives/iso/udf201-vat.iso"})
            checkSample(name, mapped, mappedFolders, ArchiveKind::Iso);
        // A damaged metadata file: its mirror; both damaged: why (there is no ISO 9660 part).
        QByteArray split = test::readFile(asset("archives/iso/udf250-split.iso"));
        split[272 * 2048 + 1] = char(split[272 * 2048 + 1] ^ 0x40); // the metadata file's entry
        QCOMPARE(int(list(split).entries.size()), int(mapped.size()) + int(mappedFolders.size()));
        split[273 * 2048 + 1] = char(split[273 * 2048 + 1] ^ 0x40); // the mirror's
        const ArchiveListing lost = list(split);
        QVERIFY(lost.entries.empty());
        QVERIFY2(lost.error.contains("UDF"), qPrintable(lost.error));
        // A VAT whose table points beyond the image: entries refused, no crash.
        QByteArray vat = test::readFile(asset("archives/iso/udf201-vat.iso"));
        for (int i = 0; i < 64; ++i)
            vat[vat.size() - 2048 + 216 + 152 + i] = char(0xEE);
        list(vat);

        const ArchiveListing image = listFile("archives/iso/udf.iso");
        const auto readme = std::find_if(image.entries.begin(), image.entries.end(), [](const ArchiveEntry &e) { return e.path == "readme.txt"; });
        QVERIFY(readme != image.entries.end());
        QCOMPARE(readme->modified, QDateTime::fromSecsSinceEpoch(1700000000));
        // A truncated image: what lies beyond its end is refused, the rest unpacks.
        const QByteArray whole = test::readFile(asset("archives/iso/joliet.iso"));
        const ArchiveListing cut = list(whole.left(whole.size() - 2048));
        const auto bigEntry = std::find_if(cut.entries.begin(), cut.entries.end(), [](const ArchiveEntry &e) { return e.path == "big.bin"; });
        QVERIFY(bigEntry != cut.entries.end());
        QVERIFY(!whyNotUnpacked(cut, int(bigEntry - cut.entries.begin())).isEmpty());
    }

    // Which programs read what; the tests' environment has none (WPLUS_ARCHIVE_TOOLS=none).
    void externalToolChoice()
    {
        QVERIFY(externalTools().empty());
        QVERIFY(toolReads(ToolKind::UnRar, ArchiveKind::Rar5) && !toolReads(ToolKind::UnRar, ArchiveKind::Zip));
        QVERIFY(toolReads(ToolKind::SevenZip, ArchiveKind::Rar4) && toolReads(ToolKind::WinRar, ArchiveKind::Zip));
        QVERIFY(toolNamesFor(ArchiveKind::Cab).contains("cabextract"));
        const ArchiveListing deflate64 = listFile("archives/deflate64.7z");
        QVERIFY(mayUnpackExternally(deflate64, 0));
        QVERIFY(!mayUnpackExternally(listFile("archives/msi/lzx.cab"), 0)); // ours now
        const std::vector<ExternalTool> tools{{ToolKind::UnRar, "unrar"}, {ToolKind::SevenZip, "7z"}, {ToolKind::Unzip, "unzip"}};
        const std::vector<ExternalTool> usable = toolsFor(tools, deflate64, 0);
        QCOMPARE(int(usable.size()), 1);
        QCOMPARE(usable[0].kind, ToolKind::SevenZip);
        // A name that looks like an option goes only to programs that get it after "--"; a
        // list-file name ("@...") to none.
        ArchiveListing hostile = deflate64;
        hostile.kind = ArchiveKind::Zip;
        const std::vector<ExternalTool> zipTools{{ToolKind::SevenZip, "7z"}, {ToolKind::Unzip, "unzip"}, {ToolKind::Unar, "unar"},
                                                 {ToolKind::Bsdtar, "bsdtar"}};
        QCOMPARE(int(toolsFor(zipTools, hostile, 0).size()), 4);
        hostile.entries[0].path = "-o/etc/x";
        const std::vector<ExternalTool> safe = toolsFor(zipTools, hostile, 0);
        QCOMPARE(int(safe.size()), 1);
        QCOMPARE(safe[0].kind, ToolKind::SevenZip);
        hostile.entries[0].path = "@list.txt";
        QVERIFY(toolsFor(zipTools, hostile, 0).empty());
        // Never for encrypted files or what our decoders unpack.
        QVERIFY(!mayUnpackExternally(listFile("archives/encrypted.zip"), 0));
        QVERIFY(!mayUnpackExternally(listFile("archives/mixed.zip"), 0));
    }

    // What our decoders lack goes through installed console programs (CAB/LZX read directly by
    // each, PPMd in 7z through extractFiles); each one that is installed is tried. Never
    // WinRAR.exe or Bandizip (window programs).
    void installedToolsUnpackWhatWeCannot()
    {
        const std::atomic_bool cancelled{false};
        int tried = 0;
        for (const ToolKind kind : {ToolKind::SevenZip, ToolKind::CabExtract, ToolKind::Unar, ToolKind::Bsdtar}) {
            const QString program = findTool(kind);
            if (program.isEmpty())
                continue;
            ++tried;
            QByteArray out;
            QString error;
            QVERIFY2(unpackWithTool({kind, program}, asset("archives/msi/lzx.cab"), "first.txt",
                                    [&](const char *bytes, qint64 length) {
                                        out.append(bytes, qsizetype(length));
                                        return true;
                                    },
                                    cancelled, error),
                     qPrintable(toolName(kind) + ": " + error));
            QVERIFY2(out == msiContent("first", 100000), qPrintable(toolName(kind)));
        }
        // A file our decoders unpack too, through the ZIP readers.
        for (const ToolKind kind : {ToolKind::SevenZip, ToolKind::Unzip, ToolKind::Bsdtar, ToolKind::Unar}) {
            const QString program = findTool(kind);
            if (program.isEmpty())
                continue;
            const Unpacked own = unpackAll("archives/mixed.zip");
            const ArchiveListing zip = listFile("archives/mixed.zip");
            for (const ArchiveEntry &e : zip.entries) {
                if (e.directory || !own.files.contains(e.path))
                    continue;
#ifdef Q_OS_WIN
                // unzip takes names in the ANSI code page on Windows (toolsFor leaves it out).
                if (kind == ToolKind::Unzip && e.path.toLatin1() != e.path.toUtf8())
                    continue;
#endif
                QByteArray out;
                QString error;
                QVERIFY2(unpackWithTool({kind, program}, asset("archives/mixed.zip"), e.path,
                                        [&](const char *bytes, qint64 length) {
                                            out.append(bytes, qsizetype(length));
                                            return true;
                                        },
                                        cancelled, error),
                         qPrintable(toolName(kind) + ": " + e.path + ": " + error));
                QVERIFY2(out == own.files.value(e.path), qPrintable(toolName(kind) + ": " + e.path));
            }
        }
        if (tried == 0)
            QSKIP("no unpacking program for CAB/LZX is installed");
        // Through extractFiles: our decoder refuses PPMd; a program that fails is followed by the next.
        ExtractJob job;
        const QByteArray bytes = test::readFile(asset("archives/deflate64.7z"));
        job.listing = std::make_shared<ArchiveListing>(list(bytes));
        job.read = [bytes](qint64 offset, qint64 length) { return bytes.mid(qsizetype(offset), qsizetype(length)); };
        job.fileSize = bytes.size();
        job.archivePath = asset("archives/deflate64.7z");
        job.tools = {{ToolKind::SevenZip, QDir(m_dir->path()).filePath("missing-7z" EXE_SUFFIX)}};
        // bsdtar (libarchive, also Windows' tar.exe) cannot unpack Deflate64 in 7z: not one of them.
        for (const ToolKind kind : {ToolKind::SevenZip, ToolKind::Unar})
            if (const QString program = findTool(kind); !program.isEmpty())
                job.tools.push_back({kind, program});
        if (job.tools.size() == 1)
            QSKIP("no unpacking program for 7z/Deflate64 is installed");
        job.targets = {{1, m_dir->filePath("lzx/second.txt")}};
        const ExtractResult result = extractFiles(job, cancelled);
        QVERIFY2(result.errors.isEmpty(), qPrintable(result.errors.join('\n')));
        QVERIFY(test::readFile(m_dir->filePath("lzx/second.txt")) == msiContent("second", 50000));
        // Nothing works: the reasons of all programs.
        job.tools = {{ToolKind::SevenZip, QDir(m_dir->path()).filePath("missing-7z" EXE_SUFFIX)}};
        job.targets = {{0, m_dir->filePath("lzx2/first.txt")}};
        const ExtractResult failed = extractFiles(job, cancelled);
        QCOMPARE(failed.errors.size(), 1);
        QVERIFY2(failed.errors[0].contains("7-Zip"), qPrintable(failed.errors[0]));
        QVERIFY(!QFile::exists(m_dir->filePath("lzx2/first.txt")));
    }

    // Programs that only unpack into a folder (WinRAR.exe, Bandizip): tried here with bsdtar.
    void unpackingThroughAFolder()
    {
        const QString bsdtar = findTool(ToolKind::Bsdtar);
        if (bsdtar.isEmpty())
            QSKIP("bsdtar is not installed");
        const std::atomic_bool cancelled{false};
        const QString archive = QDir::toNativeSeparators(asset("archives/msi/lzx.cab"));
        QByteArray out;
        QString error;
        QString used;
        QVERIFY2(unpackThroughFolder(
                     "bsdtar", bsdtar,
                     [&](const QString &folder) {
                         used = folder;
                         return QStringList{"-x", "-f", archive, "-C", QDir::toNativeSeparators(folder), "second.txt"};
                     },
                     "second.txt",
                     [&](const char *bytes, qint64 length) {
                         out.append(bytes, qsizetype(length));
                         return true;
                     },
                     cancelled, error),
                 qPrintable(error));
        QVERIFY(out == msiContent("second", 50000));
        QVERIFY(!used.isEmpty() && !QFileInfo::exists(used)); // the temporary folder is gone
        // Nothing written: an error, not an empty file.
        QVERIFY(!unpackThroughFolder(
            "bsdtar", bsdtar, [&](const QString &folder) { return QStringList{"-x", "-f", archive, "-C", QDir::toNativeSeparators(folder), "missing.txt"}; },
            "missing.txt", [](const char *, qint64) { return true; }, cancelled, error));
        QVERIFY(!error.isEmpty());
    }
};

QTEST_MAIN(TestArchives)
#include "tst_archives.moc"
