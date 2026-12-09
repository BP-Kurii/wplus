// Binary formats: JPEG with EXIF and PE in C++, PNG, BMP, GIF and the user's own
// formats from JSON descriptions; the shared analysis that colors both views; the window.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/DocumentPage.h"
#include "app/MainWindow.h"
#include "app/BinaryTextDialog.h"
#include "app/CalculatorPanel.h"
#include "app/DisassemblyPanel.h"
#include "app/HistogramPanel.h"
#include "app/StructureDialog.h"
#include "app/ValueSearchPanel.h"
#include "app/YaraPanel.h"
#include "core/TextMarks.h"
#include "core/Document.h"
#include "editor/BinaryAnalysis.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "editor/HexView.h"
#include "plugins/binary/BinaryFormats.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QRandomGenerator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QApplication>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QStatusBar>
#include <QTimer>
#include <QTreeWidget>
#include <QPlainTextEdit>
#include <QSettings>
#include <QSignalSpy>
#include <QToolButton>
#include <QDirIterator>
#include <QBuffer>
#include <QImage>
#include <QtTest>

using namespace wplus;
using namespace wplus::binary;

namespace {

// Two bytes (QByteArray{a, b} would be "a copies of b").
QByteArray pair(int first, int second)
{
    QByteArray bytes;
    bytes.append(char(first));
    bytes.append(char(second));
    return bytes;
}
QByteArray le16(int v) { return pair(v & 0xFF, (v >> 8) & 0xFF); }
QByteArray be16(int v) { return pair((v >> 8) & 0xFF, v & 0xFF); }
QByteArray le32(quint32 v) { return le16(int(v & 0xFFFF)) + le16(int(v >> 16)); }
QByteArray be32(quint32 v) { return be16(int(v >> 16)) + be16(int(v & 0xFFFF)); }

// An IFD entry: tag, type, count, value or offset (little endian).
QByteArray entry(int tag, int type, quint32 count, quint32 value) { return le16(tag) + le16(type) + le32(count) + le32(value); }

const QByteArray kDate = QByteArray("2023:11:30 21:18:29\0", 20);

// A small JPEG: SOI, APP0 JFIF, APP1 EXIF (IFD0 with Make, DateTime and a pointer to the
// Exif IFD with DateTimeOriginal), a scan with image data, EOI.
QByteArray jpeg(qint64 *dateOriginal = nullptr)
{
    QByteArray tiff = "II" + le16(42) + le32(8);
    tiff += le16(3) + entry(0x010F, 2, 4, 0x006E6143) /* "Can\0" inline */ + entry(0x0132, 2, 20, 50) + entry(0x8769, 4, 1, 70)
            + le32(0);
    tiff += kDate;                                      // 50: DateTime
    tiff += le16(1) + entry(0x9003, 2, 20, 88) + le32(0); // 70: Exif IFD
    tiff += kDate;                                      // 88: DateTimeOriginal
    QByteArray app1 = QByteArray("Exif\0\0", 6) + tiff;
    QByteArray data = QByteArray::fromHex("FFD8");
    data += QByteArray::fromHex("FFE0") + be16(16) + QByteArray("JFIF\0", 5) + QByteArray::fromHex("0101") + QByteArray(1, '\1')
            + be16(72) + be16(72) + QByteArray(2, '\0');
    const qint64 app1Start = data.size();
    data += QByteArray::fromHex("FFE1") + be16(int(app1.size()) + 2) + app1;
    if (dateOriginal)
        *dateOriginal = app1Start + 4 + 6 + 88;
    data += QByteArray::fromHex("FFDA") + be16(8) + QByteArray::fromHex("010100003F00");
    data += QByteArray::fromHex("1234FF0056"); // image data with a stuffed 0xFF
    data += QByteArray::fromHex("FFD9");
    return data;
}

BinaryStructure analyze(const BinaryFormat &format, const QByteArray &data)
{
    const std::atomic_bool cancelled = false;
    return format.analyze(data.size(), [&](qint64 offset, qint64 length) { return data.mid(offset, length); }, cancelled);
}

// The regions as "name [start, end) category/type = value" lines, for readable failures.
const BinaryRegion *find(const BinaryStructure &structure, const QString &name, bool field = true, int nth = 0)
{
    for (const BinaryRegion &region : structure.regions) {
        if (region.name == name && region.field == field && nth-- == 0)
            return &region;
    }
    return nullptr;
}

QStringList sections(const BinaryStructure &structure)
{
    QStringList list;
    for (const BinaryRegion &region : structure.regions) {
        if (!region.field)
            list << region.name;
    }
    return list;
}

std::unique_ptr<DescribedFormat> builtin(const QString &id)
{
    for (auto &format : BinaryFormatsPlugin::loadDescriptions({}, nullptr)) {
        if (format->formatId() == id)
            return std::move(format);
    }
    return nullptr;
}

} // namespace

class TestBinaryFormats : public QObject
{
    Q_OBJECT

private slots:
    void jpegWithExif()
    {
        const JpegFormat format;
        qint64 dateOriginal = 0;
        const QByteArray data = jpeg(&dateOriginal);
        QCOMPARE(format.detect(QStringLiteral("x.bin"), data), 100);
        QCOMPARE(format.detect(QStringLiteral("x.jpg"), "PNG"), 0);
        const BinaryStructure s = analyze(format, data);
        QCOMPARE(sections(s), (QStringList{"SOI (start of image)", "APP0 JFIF", "APP1 Exif", "TIFF header", "IFD0", "Exif IFD",
                                           "SOS (start of scan)", "Image data", "EOI (end of image)"}));
        // The date of the user's example: a value of its own in the EXIF segment, with its NUL.
        const BinaryRegion *date = find(s, QStringLiteral("DateTimeOriginal"), true, 1);
        QVERIFY(date);
        QCOMPARE(date->value, QStringLiteral("2023:11:30 21:18:29"));
        QCOMPARE(date->type, QStringLiteral("ASCII[20]"));
        QCOMPARE(date->start, dateOriginal);
        QCOMPARE(date->end - date->start, 20);
        QCOMPARE(s.regions[size_t(date->parent)].name, QStringLiteral("APP1 Exif"));
        QCOMPARE(s.regions[size_t(date->parent)].category, BinaryCategory::Metadata);
        const BinaryRegion *pointer = find(s, QStringLiteral("DateTimeOriginal"), true, 0);
        QVERIFY(pointer->type.startsWith(QStringLiteral("IFD entry")));
        QCOMPARE(pointer->value, QStringLiteral("→ offset 0x58"));
        // The data inspector's rows: the entry and its value elsewhere both say tag, type and value.
        for (const BinaryRegion *part : {pointer, date}) {
            const std::vector<std::pair<QString, QString>> expected{{"Tag", "DateTimeOriginal (0x9003)"},
                                                                    {"Type", "ASCII[20]"},
                                                                    {"Value", "2023:11:30 21:18:29"},
                                                                    {"IFD", "Exif IFD"}};
            QCOMPARE(part->details, expected);
        }
        QCOMPARE(find(s, QStringLiteral("Make"))->value, QStringLiteral("Can")); // a value inside its entry
        QCOMPARE(find(s, QStringLiteral("Units"))->value, QStringLiteral("1 = dots per inch"));
        const BinaryRegion *image = find(s, QStringLiteral("Image data"), false);
        QCOMPARE(image->end - image->start, 5); // up to the EOI marker, over the stuffed FF 00
        QCOMPARE(image->category, BinaryCategory::Data);
    }

    void peExecutable()
    {
        QByteArray data(0x214, '\0');
        data.replace(0, 2, "MZ");
        data.replace(0x3C, 4, le32(0x80));
        data.replace(0x80, 4, QByteArray("PE\0\0", 4));
        data.replace(0x84, 20, le16(0x8664) + le16(1) + le32(1700000000) + le32(0) + le32(0) + le16(0xF0) + le16(0x0022));
        data.replace(0x98, 2, le16(0x20B));            // PE32+
        data.replace(0x98 + 108, 4, le32(16));         // NumberOfRvaAndSizes
        data.replace(0x188, 8, QByteArray(".text\0\0\0", 8));
        data.replace(0x188 + 16, 8, le32(0x10) + le32(0x200)); // SizeOfRawData, PointerToRawData
        const PeFormat format;
        QCOMPARE(format.detect(QStringLiteral("app.exe"), data), 100);
        const BinaryStructure s = analyze(format, data);
        QCOMPARE(sections(s), (QStringList{"DOS header", "DOS stub", "PE signature", "COFF header", "Optional header",
                                           "Data directories", "Section table", ".text header", ".text", "Overlay"}));
        QCOMPARE(find(s, QStringLiteral("Machine"))->value, QStringLiteral("34404 (0x8664) = x64 (AMD64)"));
        QCOMPARE(find(s, QStringLiteral("TimeDateStamp"))->value, QStringLiteral("2023-11-14 22:13:20 UTC"));
        QVERIFY(find(s, QStringLiteral("Magic"))->value.endsWith(QStringLiteral("PE32+ (64 bit)")));
        QVERIFY(find(s, QStringLiteral("Characteristics"))->value.contains(QStringLiteral("large address aware")));
        const BinaryRegion *text = find(s, QStringLiteral(".text"), false);
        QCOMPARE(text->start, 0x200);
        QCOMPARE(text->end, 0x210);
        QCOMPARE(find(s, QStringLiteral("Overlay"), false)->start, 0x210);
    }

    void pngDescription()
    {
        const auto format = builtin(QStringLiteral("png"));
        QVERIFY(format);
        QByteArray data = QByteArray::fromHex("89504E470D0A1A0A");
        data += be32(13) + "IHDR" + be32(16) + be32(8) + QByteArray::fromHex("0806000000") + be32(0);
        data += be32(11) + "tEXt" + QByteArray("Title\0Hello", 11) + be32(0);
        data += be32(4) + "IDAT" + QByteArray::fromHex("01020304") + be32(0);
        data += be32(0) + "IEND" + be32(0);
        QCOMPARE(format->detect(QStringLiteral("picture"), data), 90);
        const BinaryStructure s = analyze(*format, data);
        QCOMPARE(sections(s), (QStringList{"Signature", "IHDR chunk", "Data", "tEXt chunk", "Data", "IDAT chunk", "Data",
                                           "IEND chunk", "Data"}));
        QCOMPARE(find(s, QStringLiteral("Width"))->value, QStringLiteral("16 (0x10)"));
        QCOMPARE(find(s, QStringLiteral("ColorType"))->value, QStringLiteral("6 = RGBA"));
        QCOMPARE(find(s, QStringLiteral("Keyword"))->value, QStringLiteral("Title"));
        QCOMPARE(find(s, QStringLiteral("Text"))->value, QStringLiteral("Hello"));
        QCOMPARE(find(s, QStringLiteral("tEXt chunk"), false)->category, BinaryCategory::Metadata);
        QCOMPARE(find(s, QStringLiteral("IDAT chunk"), false)->category, BinaryCategory::Data);
        QCOMPARE(find(s, QStringLiteral("IHDR chunk"), false)->category, BinaryCategory::Header);
        QCOMPARE(find(s, QStringLiteral("IEND chunk"), false)->end, data.size());
    }

    void bmpDescription()
    {
        const auto format = builtin(QStringLiteral("bmp"));
        QVERIFY(format);
        // 2x1 pixels, 24 bit: no color table.
        QByteArray plain = "BM" + le32(62) + le32(0) + le32(54);
        plain += le32(40) + le32(2) + le32(1) + le16(1) + le16(24) + le32(0) + le32(8) + le32(0) + le32(0) + le32(0) + le32(0);
        plain += QByteArray(8, '\x7F');
        BinaryStructure s = analyze(*format, plain);
        QCOMPARE(sections(s), (QStringList{"File header", "DIB header", "Pixel data"}));
        QCOMPARE(find(s, QStringLiteral("Pixel data"), false)->start, 54);
        QCOMPARE(find(s, QStringLiteral("BitsPerPixel"))->value, QStringLiteral("24 (0x18)"));
        // 8 bit with two palette entries.
        QByteArray paletted = "BM" + le32(64) + le32(0) + le32(62);
        paletted += le32(40) + le32(2) + le32(1) + le16(1) + le16(8) + le32(0) + le32(4) + le32(0) + le32(0) + le32(2) + le32(0);
        paletted += QByteArray::fromHex("000000FFFFFFFF00") + QByteArray::fromHex("01000000");
        s = analyze(*format, paletted);
        QCOMPARE(sections(s), (QStringList{"File header", "DIB header", "Color table", "Pixel data"}));
        QCOMPARE(find(s, QStringLiteral("Color table"), false)->end, 62);
    }

    void zipDescription()
    {
        const auto format = builtin(QStringLiteral("zip"));
        QVERIFY(format);
        QByteArray data;
        QList<qint64> offsets;
        const QList<std::pair<QByteArray, QByteArray>> files{{"a.txt", "hello"}, {"b.txt", "world"}};
        for (const auto &[name, content] : files) {
            offsets << data.size();
            data += le32(0x04034B50) + le16(20) + le16(0) + le16(0) + le16(0) + le16(0) + le32(0) + le32(quint32(content.size()))
                    + le32(quint32(content.size())) + le16(int(name.size())) + le16(0) + name + content;
        }
        const qint64 directory = data.size();
        for (int i = 0; i < files.size(); ++i) {
            const auto &[name, content] = files[i];
            data += le32(0x02014B50) + le16(20) + le16(20) + le16(0) + le16(8) + le16(0) + le16(0) + le32(0)
                    + le32(quint32(content.size())) + le32(quint32(content.size())) + le16(int(name.size())) + le16(0) + le16(0)
                    + le16(0) + le16(0) + le32(0) + le32(quint32(offsets[i])) + name;
        }
        const qint64 directorySize = data.size() - directory;
        data += le32(0x06054B50) + le16(0) + le16(0) + le16(2) + le16(2) + le32(quint32(directorySize)) + le32(quint32(directory)) + le16(0);
        QCOMPARE(format->detect(QStringLiteral("report.docx"), data), 100);
        const BinaryStructure s = analyze(*format, data);
        QCOMPARE(sections(s), (QStringList{"Local file: a.txt", "File data", "Local file: b.txt", "File data", "Central directory: a.txt",
                                           "Central directory: b.txt", "End of central directory"}));
        QCOMPARE(find(s, QStringLiteral("Signature"))->value, QStringLiteral("67324752 (0x4034B50) = local file header"));
        QCOMPARE(find(s, QStringLiteral("Compression"), true, 2)->value, QStringLiteral("8 = deflate"));
        QCOMPARE(find(s, QStringLiteral("Local file: a.txt"), false)->category, BinaryCategory::Header);
        QCOMPARE(find(s, QStringLiteral("Central directory: b.txt"), false)->category, BinaryCategory::Index);
        const BinaryRegion *content = find(s, QStringLiteral("File data"), false, 1);
        QCOMPARE(data.mid(content->start, content->end - content->start), QByteArray("world"));
        QCOMPARE(content->category, BinaryCategory::Data);
        QCOMPARE(find(s, QStringLiteral("Entries"))->value, QStringLiteral("2"));
    }

    void mp3Description()
    {
        const auto format = builtin(QStringLiteral("mp3"));
        QVERIFY(format);
        // ID3v2.3: a title frame and 4 bytes of padding.
        const QByteArray title = "TIT2" + be32(6) + le16(0) + QByteArray(1, '\0') + "Hello";
        QByteArray data = "ID3" + QByteArray::fromHex("030000") + be32(quint32(title.size() + 4)) + title + QByteArray(4, '\0');
        const qint64 audio = data.size();
        // Three MPEG-1 Layer III frames, 128 kbit/s, 44.1 kHz: 417 bytes each.
        for (int i = 0; i < 3; ++i)
            data += QByteArray::fromHex("FFFB9000") + QByteArray(413, char(i + 1));
        // ID3v1 at the end.
        data += "TAG" + QByteArray("Song").leftJustified(30, '\0') + QByteArray("Band").leftJustified(30, '\0')
                + QByteArray(30, '\0') + "2023" + QByteArray(30, '\0') + QByteArray(1, '\x11');
        QCOMPARE(format->detect(QStringLiteral("song.mp3"), data), 70);
        const BinaryStructure s = analyze(*format, data);
        QCOMPARE(sections(s), (QStringList{"ID3v2 tag", "ID3v2 header", "TIT2 (title)", "Content", "Padding", "Audio frames",
                                           "MPEG frame (128 kbit/s, 44100 Hz)", "MPEG frame (128 kbit/s, 44100 Hz)",
                                           "MPEG frame (128 kbit/s, 44100 Hz)", "ID3v1 tag"}));
        QCOMPARE(find(s, QStringLiteral("Text"))->value, QStringLiteral("Hello"));
        QCOMPARE(find(s, QStringLiteral("Encoding"))->value, QStringLiteral("0 = ISO-8859-1"));
        QCOMPARE(find(s, QStringLiteral("Padding"), false)->category, BinaryCategory::Padding);
        const BinaryRegion *frames = find(s, QStringLiteral("Audio frames"), false);
        QCOMPARE(frames->start, audio);
        QCOMPARE(frames->end - frames->start, 3 * 417);
        QCOMPARE(find(s, QStringLiteral("Title"))->value, QStringLiteral("Song"));
        QCOMPARE(find(s, QStringLiteral("Year"))->value, QStringLiteral("2023"));
        QCOMPARE(find(s, QStringLiteral("ID3v1 tag"), false)->start, data.size() - 128);
    }

    void gifDescriptionWithBitOperations()
    {
        const auto format = builtin(QStringLiteral("gif"));
        QVERIFY(format);
        QByteArray data = "GIF89a" + le16(10) + le16(10) + QByteArray::fromHex("810000"); // global table of 2^(1+1) colors
        data += QByteArray(12, '\x55') + ",rest of the file";
        const BinaryStructure s = analyze(*format, data);
        const BinaryRegion *table = find(s, QStringLiteral("Global color table"), false);
        QVERIFY(table);
        QCOMPARE(table->end - table->start, 12);
        QCOMPARE(find(s, QStringLiteral("Blocks (images and extensions)"), false)->start, 25);
    }

    // Every sample in assets-test/binary-formats (made by tools/testassets/make_binary_samples.py):
    // recognized by its content, and the sections and values in expected.json found.
    void samples_data()
    {
        QTest::addColumn<QString>("file");
        QFile file(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/expected.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject all = QJsonDocument::fromJson(file.readAll()).object();
        QVERIFY(all.size() >= 30);
        for (auto it = all.begin(); it != all.end(); ++it)
            QTest::newRow(qPrintable(it.key())) << it.key();
    }
    void samples()
    {
        QFETCH(QString, file);
        const QString folder = QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/");
        QFile expectedFile(folder + QStringLiteral("expected.json"));
        QVERIFY(expectedFile.open(QIODevice::ReadOnly));
        const QJsonObject expected = QJsonDocument::fromJson(expectedFile.readAll()).object().value(file).toObject();
        const QByteArray data = test::readFile(folder + file);
        QVERIFY(!data.isEmpty());

        // The best format by detection (as the window picks it).
        const auto formats = BinaryFormatsPlugin::loadDescriptions({}, nullptr);
        JpegFormat jpeg;
        PeFormat pe;
        std::vector<const BinaryFormat *> candidates{&jpeg, &pe};
        for (const auto &format : formats)
            candidates.push_back(format.get());
        const BinaryFormat *best = nullptr;
        int bestScore = 0;
        for (const BinaryFormat *format : candidates) {
            const int score = format->detect(folder + file, data.left(64 * 1024));
            if (score > bestScore) {
                best = format;
                bestScore = score;
            }
        }
        QVERIFY2(best, "no format recognized the file");
        QCOMPARE(best->formatId(), expected.value(QStringLiteral("format")).toString());

        const BinaryStructure structure = analyze(*best, data);
        QStringList names;
        for (const BinaryRegion &region : structure.regions) {
            QVERIFY2(region.start >= 0 && region.end <= data.size() && region.start <= region.end,
                     qPrintable(QStringLiteral("%1 [%2, %3)").arg(region.name).arg(region.start).arg(region.end)));
            if (region.parent >= 0)
                QVERIFY(region.parent < int(structure.regions.size()));
            if (!region.field)
                names << region.name;
        }
        for (const QJsonValue &section : expected.value(QStringLiteral("sections")).toArray())
            QVERIFY2(names.contains(section.toString()),
                     qPrintable(QStringLiteral("missing section \"%1\"; sections: %2").arg(section.toString(), names.join(QStringLiteral(" | ")))));
        const QJsonObject fields = expected.value(QStringLiteral("fields")).toObject();
        for (auto it = fields.begin(); it != fields.end(); ++it) {
            bool found = false;
            QStringList values;
            for (const BinaryRegion &region : structure.regions) {
                if (region.field && region.name == it.key()) {
                    values << region.value;
                    found = found || region.value.contains(it.value().toString());
                }
            }
            QVERIFY2(found, qPrintable(QStringLiteral("field %1 should contain \"%2\"; found: %3").arg(it.key(), it.value().toString(), values.join(QStringLiteral(" | ")))));
        }
    }

    // Descriptions run on whatever matches their magic bytes: every one over every sample and
    // over random bytes ends, stays inside the file and is quick.
    void everyFormatSurvivesForeignData()
    {
        const QString folder = QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/");
        std::vector<QByteArray> inputs;
        for (const QString &name : QDir(folder).entryList(QDir::Files))
            if (name != QStringLiteral("expected.json"))
                inputs.push_back(test::readFile(folder + name).left(16384)); // the start is enough to be robust; keeps Debug quick
        QRandomGenerator random(42);
        for (int i = 0; i < 20; ++i) {
            QByteArray noise(int(random.bounded(1, 4096)), Qt::Uninitialized);
            for (char &c : noise)
                c = char(random.bounded(256));
            inputs.push_back(noise);
        }
        const auto formats = BinaryFormatsPlugin::loadDescriptions({}, nullptr);
        for (const auto &format : formats) {
            QElapsedTimer one;
            one.start();
            for (const QByteArray &data : inputs) {
                const BinaryStructure structure = analyze(*format, data);
                for (const BinaryRegion &region : structure.regions)
                    QVERIFY2(region.start >= 0 && region.end <= data.size(), qPrintable(format->formatId()));
            }
            if (qEnvironmentVariableIsSet("WPLUS_BINARY_TIMES"))
                qInfo() << format->formatId() << one.elapsed() << "ms";
            // Catches hangs per format (in Debug the slowest takes about 17 s alone; a sum over all
            // 86 formats failed under the load of the parallel test run, 2026-11-14).
            QVERIFY2(one.elapsed() < 60000, qPrintable(QStringLiteral("%1: %2 ms").arg(format->formatId()).arg(one.elapsed())));
        }
    }

    // Unreal save games from a folder of your own (WPLUS_GVAS_DIR=<folder>, searched with
    // sub-folders): each .sav is recognized, analyzed quickly and inside the file; prints per
    // file how much is read as fields, how much stays raw ("Data" rests) and where it ends.
    void gvasFilesFromAFolder()
    {
        const QString folder = qEnvironmentVariable("WPLUS_GVAS_DIR");
        if (folder.isEmpty())
            QSKIP("set WPLUS_GVAS_DIR=<folder with .sav files>");
        const auto formats = BinaryFormatsPlugin::loadDescriptions({}, nullptr);
        const BinaryFormat *gvas = nullptr;
        for (const auto &format : formats)
            if (format->formatId() == QLatin1String("gvas"))
                gvas = format.get();
        QVERIFY(gvas);
        QDirIterator it(folder, {QStringLiteral("*.sav")}, QDir::Files, QDirIterator::Subdirectories);
        int files = 0;
        while (it.hasNext()) {
            const QString path = it.next();
            const QByteArray data = test::readFile(path);
            ++files;
            int best = 0;
            QString winner;
            for (const auto &format : formats) {
                const int score = format->detect(QFileInfo(path).fileName(), QByteArrayView(data).left(4096));
                if (score > best) {
                    best = score;
                    winner = format->formatId();
                }
            }
            QElapsedTimer timer;
            timer.start();
            const BinaryStructure structure = analyze(*gvas, data);
            const qint64 ms = timer.elapsed();
            // Bytes covered by a section or field (understood), raw rests ("Data") and the part
            // beyond the limit of parts ("Not analyzed").
            std::vector<char> read(size_t(data.size()), 0);
            qint64 raw = 0, end = 0, unanalyzed = 0;
            int properties = 0;
            for (const BinaryRegion &region : structure.regions) {
                QVERIFY2(region.start >= 0 && region.end <= data.size(), qPrintable(path));
                end = std::max(end, region.end);
                if (!region.field && region.name.contains(QLatin1String(": ")))
                    ++properties;
                const bool rest = region.field && region.name == QLatin1String("Data");
                const bool beyond = region.name.startsWith(QLatin1String("Not analyzed"));
                if (rest)
                    raw += region.end - region.start;
                if (beyond)
                    unanalyzed += region.end - region.start;
                for (qint64 i = region.start; i < region.end; ++i)
                    if (rest || beyond)
                        read[size_t(i)] = 2;
                    else if (read[size_t(i)] == 0)
                        read[size_t(i)] = 1;
            }
            const qint64 fields = std::count(read.begin(), read.end(), char(1));
            const double size = std::max<double>(1, data.size());
            qInfo().noquote() << QStringLiteral("%1: %2 bytes, detected as %3, %4 properties, %5% understood, %6% raw, %10% beyond the limit of parts, ends at %7 of %8, %9 ms")
                                     .arg(QDir(folder).relativeFilePath(path))
                                     .arg(data.size())
                                     .arg(winner)
                                     .arg(properties)
                                     .arg(100.0 * double(fields) / size, 0, 'f', 1)
                                     .arg(100.0 * double(raw) / size, 0, 'f', 1)
                                     .arg(end)
                                     .arg(data.size())
                                     .arg(ms)
                                     .arg(100.0 * double(unanalyzed) / size, 0, 'f', 1);
            QCOMPARE(winner, QStringLiteral("gvas"));
            // Beyond the limit of parts: piece by piece, each window from where the
            // last one stopped, until the whole file was split.
            if (unanalyzed > 0) {
                auto *windows = dynamic_cast<const BinaryWindows *>(gvas);
                QVERIFY(windows);
                const std::function<QByteArray(qint64, qint64)> reader = [&data](qint64 offset, qint64 length) {
                    return data.mid(offset, length);
                };
                const std::atomic_bool cancelled = false;
                qint64 from = 0, slowest = 0, pieces = 0, raw2 = 0;
                QElapsedTimer all;
                all.start();
                while (from < data.size()) {
                    QElapsedTimer one;
                    one.start();
                    const BinaryWindow window = windows->analyzeFrom(data.size(), reader, cancelled, from);
                    slowest = std::max(slowest, one.elapsed());
                    ++pieces;
                    QVERIFY2(window.from == from, qPrintable(path));
                    QVERIFY2(window.to > from, qPrintable(QStringLiteral("%1: no progress at %2").arg(path).arg(from)));
                    for (const BinaryRegion &region : window.structure.regions)
                        if (region.field && region.name == QLatin1String("Data") && region.start >= from && region.start < window.to)
                            raw2 += region.end - region.start;
                    from = window.to;
                }
                qInfo().noquote() << QStringLiteral("  in %1 pieces: %2% raw, %3 ms in all, the slowest piece %4 ms")
                                         .arg(pieces)
                                         .arg(100.0 * double(raw2) / size, 0, 'f', 1)
                                         .arg(all.elapsed())
                                         .arg(slowest);
            }
            if (!qEnvironmentVariableIsSet("WPLUS_GVAS_DETAILS"))
                continue;
            // Where the raw rests are: bytes per enclosing section name (property and struct type).
            QMap<QString, QPair<int, qint64>> rests;
            for (const BinaryRegion &region : structure.regions) {
                if (!region.field || region.name != QLatin1String("Data"))
                    continue;
                QStringList chain;
                for (int p = region.parent; p >= 0 && chain.size() < 2; p = structure.regions[size_t(p)].parent)
                    chain.prepend(structure.regions[size_t(p)].name.section(QLatin1Char(':'), -1).trimmed());
                auto &entry = rests[chain.join(QLatin1String(" / "))];
                entry.first++;
                entry.second += region.end - region.start;
            }
            QList<QPair<qint64, QString>> sorted;
            for (auto rest = rests.cbegin(); rest != rests.cend(); ++rest)
                sorted.append({rest.value().second, QStringLiteral("%1 x, %2 bytes: %3").arg(rest.value().first).arg(rest.value().second).arg(rest.key())});
            std::sort(sorted.begin(), sorted.end(), [](const auto &x, const auto &y) { return x.first > y.first; });
            for (qsizetype i = 0; i < std::min<qsizetype>(sorted.size(), 8); ++i)
                qInfo().noquote() << "    raw" << sorted[i].second;
            // The largest rests in detail: the fields before them and their first bytes.
            std::vector<size_t> largest;
            for (size_t i = 0; i < structure.regions.size(); ++i)
                if (structure.regions[i].field && structure.regions[i].name == QLatin1String("Data"))
                    largest.push_back(i);
            std::sort(largest.begin(), largest.end(), [&](size_t x, size_t y) {
                const auto &a = structure.regions[x], &b = structure.regions[y];
                return a.end - a.start > b.end - b.start;
            });
            for (size_t k = 0; k < std::min<size_t>(largest.size(), 4); ++k) {
                const BinaryRegion &rest = structure.regions[largest[k]];
                QStringList before;
                for (size_t i = largest[k] > 14 ? largest[k] - 14 : 0; i < largest[k]; ++i) {
                    const BinaryRegion &r = structure.regions[i];
                    before << (r.field ? r.name + QLatin1Char('=') + r.value.left(50) : QStringLiteral("> ") + r.name);
                }
                qInfo().noquote() << QStringLiteral("    rest [%1..%2): %3").arg(rest.start).arg(rest.end).arg(before.join(QLatin1String(" ; ")));
                qInfo().noquote() << QStringLiteral("      bytes: %1").arg(QString::fromLatin1(data.mid(rest.start, 96).toHex(' ')));
            }
            // WPLUS_GVAS_RANGE=<from>-<to>: every region starting in that range (for one file).
            const QStringList range = qEnvironmentVariable("WPLUS_GVAS_RANGE").split(QLatin1Char('-'));
            if (range.size() == 2 && path.contains(qEnvironmentVariable("WPLUS_GVAS_FILE"))) {
                for (const BinaryRegion &r : structure.regions)
                    if (r.start >= range[0].toLongLong() && r.start < range[1].toLongLong()) {
                        int depth = 0;
                        for (int q = r.parent; q >= 0; q = structure.regions[size_t(q)].parent)
                            ++depth;
                        qInfo().noquote() << QStringLiteral("%1[%2..%3) %4%5%6").arg(QString(depth * 2, QLatin1Char(' '))).arg(r.start).arg(r.end)
                                                 .arg(r.field ? QString() : QStringLiteral("> "), r.name,
                                                      r.value.isEmpty() ? QString() : QStringLiteral(" = ") + r.value.left(70));
                    }
            }
            // The first and last regions: the header and where reading stopped.
            const auto line = [&](const BinaryRegion &r) {
                return QStringLiteral("    [%1..%2) %3%4%5").arg(r.start).arg(r.end).arg(r.field ? QString() : QStringLiteral("> "), r.name,
                                                                   r.value.isEmpty() ? QString() : QStringLiteral(" = ") + r.value.left(60));
            };
            const size_t n = structure.regions.size();
            for (size_t i = 0; i < std::min<size_t>(n, properties == 0 ? 40 : 0); ++i)
                qInfo().noquote() << line(structure.regions[i]);
            if (end < data.size())
                for (size_t i = n > 12 ? n - 12 : 0; i < n; ++i)
                    qInfo().noquote() << line(structure.regions[i]);
        }
        QVERIFY2(files > 0, qPrintable(folder));
    }

    // Real Windows files: the resource tree with version strings and manifest, and .NET metadata.
    void windowsResources()
    {
#ifndef Q_OS_WIN
        QSKIP("Windows system files");
#else
        const auto load = [](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QByteArray cmd = load(QStringLiteral("C:/Windows/System32/cmd.exe"));
        if (cmd.isEmpty())
            QSKIP("cmd.exe not readable");
        PeFormat pe;
        const BinaryStructure s = analyze(pe, cmd);
        QVERIFY(find(s, QStringLiteral("Resources"), false));
        const BinaryRegion *company = find(s, QStringLiteral("CompanyName"));
        QVERIFY(company);
        QVERIFY2(company->value.contains(QStringLiteral("Microsoft")), qPrintable(company->value));
        QVERIFY(find(s, QStringLiteral("FileVersion (fixed)")));
        bool manifest = false;
        for (const BinaryRegion &region : s.regions)
            manifest = manifest || (!region.field && region.name.startsWith(QStringLiteral("manifest")));
        QVERIFY(manifest);
        const QByteArray dotnet = load(QStringLiteral("C:/Windows/Microsoft.NET/Framework64/v4.0.30319/System.dll"));
        if (dotnet.isEmpty())
            return;
        const BinaryStructure d = analyze(pe, dotnet);
        QVERIFY(find(d, QStringLiteral("CLR runtime header (.NET)"), false));
        QVERIFY(find(d, QStringLiteral("#Strings stream (names)"), false));
        QVERIFY(find(d, QStringLiteral("Version"))->value.startsWith(QStringLiteral("v4.")));
#endif
    }

    // The first bytes decide, not the name: a GVAS save game called .dat, a PDF called .bin.
    void magicBytesWinOverTheName()
    {
        const auto formats = BinaryFormatsPlugin::loadDescriptions({}, nullptr);
        const auto best = [&](const QString &name, const QByteArray &head) {
            QString id;
            int score = 0;
            for (const auto &format : formats) {
                if (const int s = format->detect(name, head); s > score) {
                    score = s;
                    id = format->formatId();
                }
            }
            return id;
        };
        QCOMPARE(best(QStringLiteral("save.dat"), QByteArray("GVAS\x02\0\0\0", 8)), QStringLiteral("gvas"));
        QCOMPARE(best(QStringLiteral("file.bin"), QByteArray("%PDF-1.4\n")), QStringLiteral("pdf"));
        QCOMPARE(best(QStringLiteral("other.sav"), QByteArray("not a save game")), QString());
        // Java class and Mach-O universal binary share CAFEBABE.
        QCOMPARE(best(QStringLiteral("A"), QByteArray::fromHex("CAFEBABE00000041")), QStringLiteral("javaclass"));
        QCOMPARE(best(QStringLiteral("A"), QByteArray::fromHex("CAFEBABE00000002")), QStringLiteral("macho-fat"));
    }

    void ownFormatsAreReadFromTheFolder()
    {
        QTemporaryDir dir;
        test::writeFile(dir, "demo.json", R"({
            "id": "demo", "name": "Demo", "magic": [{"offset": 0, "hex": "44454D4F"}], "byteOrder": "big",
            "items": [
              {"section": "Header", "category": "header", "items": [
                {"field": "Magic", "type": "char[4]"}, {"field": "Count", "type": "u8", "id": "count"}]},
              {"repeat": "count", "section": "Entry {name}", "category": "data", "items": [
                {"field": "Name", "type": "char[3]", "id": "name"}, {"field": "Value", "type": "u16le"}]}
            ]})");
        test::writeFile(dir, "broken.json", R"({"name": "no id"})");
        test::writeFile(dir, "png.json", R"({"id": "png", "name": "My PNG", "extensions": ["png"], "items": []})");
        QStringList errors;
        const auto formats = BinaryFormatsPlugin::loadDescriptions(dir.path(), &errors);
        QCOMPARE(errors.size(), 1);
        QVERIFY(errors.first().contains(QStringLiteral("broken.json")));
        const auto byId = [&](const QString &id) -> const DescribedFormat * {
            for (const auto &format : formats) {
                if (format->formatId() == id)
                    return format.get();
            }
            return nullptr;
        };
        QCOMPARE(byId(QStringLiteral("png"))->formatName(), QStringLiteral("My PNG")); // replaces the built-in one
        QVERIFY(byId(QStringLiteral("bmp")));
        const DescribedFormat *demo = byId(QStringLiteral("demo"));
        QVERIFY(demo);
        const QByteArray data = "DEMO" + QByteArray(1, '\2') + "abc" + le16(7) + "xyz" + le16(300);
        QCOMPARE(demo->detect(QStringLiteral("file.dat"), data), 90);
        const BinaryStructure s = analyze(*demo, data);
        QCOMPARE(sections(s), (QStringList{"Header", "Entry abc", "Entry xyz"}));
        QCOMPARE(find(s, QStringLiteral("Value"), true, 1)->value, QStringLiteral("300 (0x12C)"));
        QCOMPARE(find(s, QStringLiteral("Value"))->type, QStringLiteral("UInt16 LE"));
    }

    // Nested parts keep the values of the enclosing one: "local" ids and the repeat's "index"
    // (GVAS: a struct inside an array element changed the array's struct name, 2026-11-14).
    void nestedPartsDoNotChangeTheEnclosingValues()
    {
        QTemporaryDir dir;
        // A list of groups; a group has a kind (A or B) and entries, an entry may hold a group.
        test::writeFile(dir, "nest.json", R"({
            "id": "nest", "name": "Nest", "magic": [{"offset": 0, "text": "NEST"}],
            "types": {
              "group": {"local": ["kind", "count"], "section": "Group {kind}", "items": [
                {"field": "Kind", "type": "char[1]", "id": "kind"},
                {"field": "Count", "type": "u8", "id": "count"},
                {"repeat": "count", "section": "Entry {index}", "items": [
                  {"switch": "kind", "cases": {
                    "A": [{"field": "Value", "type": "u8"}],
                    "B": [{"use": "group"}]}}]}]}},
            "items": [{"field": "Magic", "type": "char[4]"}, {"use": "group"}]})");
        const auto formats = BinaryFormatsPlugin::loadDescriptions(dir.path(), nullptr);
        const DescribedFormat *nest = nullptr;
        for (const auto &format : formats)
            if (format->formatId() == QLatin1String("nest"))
                nest = format.get();
        QVERIFY(nest);
        // Group B with 3 entries; each holds a group A with one value.
        const QByteArray data = QByteArray("NEST") + "B" + char(3) + "A" + char(1) + char(10) + "A" + char(1) + char(11) + "A" + char(1) + char(12);
        const BinaryStructure s = analyze(*nest, data);
        QCOMPARE(sections(s), (QStringList{"Group B", "Entry 0", "Group A", "Entry 0", "Entry 1", "Group A", "Entry 0",
                                           "Entry 2", "Group A", "Entry 0"}));
        QCOMPARE(find(s, QStringLiteral("Value"), true, 2)->value, QStringLiteral("12 (0xC)")); // all three read
    }

    // The limit of parts: what was not looked at is marked as such, not as unknown data.
    void partsBeyondTheLimitAreMarked()
    {
        QTemporaryDir dir;
        test::writeFile(dir, "many.json", R"({
            "id": "many", "name": "Many", "magic": [{"offset": 0, "text": "MANY"}],
            "items": [{"field": "Magic", "type": "char[4]"},
                      {"section": "Values", "rest": "Data", "size": "rest", "items": [
                        {"repeat": "toEnd", "section": "Pair", "items": [{"field": "A", "type": "u8"}, {"field": "B", "type": "u8"}]}]}]})");
        const auto formats = BinaryFormatsPlugin::loadDescriptions(dir.path(), nullptr);
        const DescribedFormat *many = nullptr;
        for (const auto &format : formats)
            if (format->formatId() == QLatin1String("many"))
                many = format.get();
        QVERIFY(many);
        const BinaryStructure s = analyze(*many, "MANY" + QByteArray(300000, char(1)));
        const BinaryRegion &last = s.regions.back();
        QVERIFY2(last.name.startsWith(QLatin1String("Not analyzed")), qPrintable(last.name));
        QCOMPARE(last.end, qint64(300004));
        QVERIFY(!find(s, QStringLiteral("Data")));

        // Piece by piece: the next window starts where the parts stopped; before it
        // only the sections around later parts and a marker are left.
        const QByteArray data = "MANY" + QByteArray(300000, char(1));
        const std::function<QByteArray(qint64, qint64)> read = [&data](qint64 offset, qint64 length) { return data.mid(offset, length); };
        const std::atomic_bool cancelled = false;
        const BinaryWindow first = many->analyzeFrom(data.size(), read, cancelled, 0);
        QCOMPARE(first.from, qint64(0));
        QVERIFY(first.to > 4 && first.to < data.size());
        QCOMPARE(first.structure.regions.back().start, first.to);
        const BinaryWindow second = many->analyzeFrom(data.size(), read, cancelled, first.to);
        QCOMPARE(second.from, first.to);
        QVERIFY(second.to > second.from);
        const BinaryRegion *marker = find(second.structure, QStringLiteral("Not analyzed yet (before the analyzed part; analyzed when you go there)"));
        QVERIFY(marker);
        QCOMPARE(marker->start, qint64(0));
        QCOMPARE(marker->end, first.to);
        QVERIFY(find(second.structure, QStringLiteral("Values"), false)); // the section around the parts
        QVERIFY(!find(second.structure, QStringLiteral("Magic")));  // a field before the window
        int pairs = 0;
        for (const BinaryRegion &region : second.structure.regions) {
            if (region.name == QLatin1String("Pair")) {
                QVERIFY(region.start >= first.to);
                pairs += region.start < second.to ? 1 : 0; // the one at the end was begun, not read
            }
        }
        QCOMPARE(qint64(pairs), (second.to - first.to) / 2);
        const BinaryWindow third = many->analyzeFrom(data.size(), read, cancelled, second.to);
        QCOMPARE(third.to, qint64(data.size())); // the last piece reaches the end
        QVERIFY(!find(third.structure, QStringLiteral("Data")));
    }

    // Game profiles: names for a game's values and structures of its own, chosen by
    // the save game class; "Name This Value" writes them.
    void gameProfilesNameValuesAndAddStructures()
    {
        auto formats = BinaryFormatsPlugin::loadDescriptions({}, nullptr);
        DescribedFormat *gvas = nullptr;
        for (auto &format : formats)
            if (format->formatId() == QLatin1String("gvas"))
                gvas = format.get();
        QVERIFY(gvas);
        QCOMPARE(gvas->profileIds(), QStringList{QStringLiteral("saveGameClass")});
        const QByteArray save = test::readFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/slot1.sav"));
        const BinaryStructure plain = analyze(*gvas, save);
        const BinaryRegion *saveClass = find(plain, QStringLiteral("SaveGameClass"));
        QVERIFY(saveClass && !saveClass->value.isEmpty());
        // A top-level property and a struct value.
        const BinaryRegion *property = nullptr;
        for (const BinaryRegion &region : plain.regions) {
            if (!property && !region.field && region.name.contains(QLatin1String("Property")) && region.parent >= 0
                && plain.regions[size_t(region.parent)].name == QLatin1String("Properties"))
                property = &region;
        }
        QVERIFY(property);
        const QString key = property->name.section(QLatin1Char(':'), 0, 0);
        const auto profile = [](const QString &json) {
            QString error;
            auto parsed = DescribedFormat::profileFromJson(json.toUtf8(), &error);
            if (!parsed)
                qWarning() << error;
            return parsed;
        };
        const QJsonObject json{{QStringLiteral("name"), QStringLiteral("Test game")},
                               {QStringLiteral("match"), QJsonObject{{QStringLiteral("saveGameClass"), saveClass->value.left(4) + QLatin1Char('*')}}},
                               {QStringLiteral("labels"), QJsonObject{{key, QStringLiteral("Munition")}}}};
        const auto fitting = profile(QString::fromUtf8(QJsonDocument(json).toJson()));
        QVERIFY(fitting);
        // Another game's profile does nothing.
        QJsonObject other = json;
        other.insert(QStringLiteral("match"), QJsonObject{{QStringLiteral("saveGameClass"), QStringLiteral("Other*")}});
        gvas->setProfiles({*profile(QString::fromUtf8(QJsonDocument(other).toJson()))});
        QVERIFY(!find(analyze(*gvas, save), QStringLiteral("Munition · ") + property->name, false));
        gvas->setProfiles({*fitting});
        const BinaryStructure named = analyze(*gvas, save);
        const BinaryRegion *labelled = find(named, QStringLiteral("Munition · ") + property->name, false);
        QVERIFY(labelled);
        QVERIFY(!labelled->details.empty());
        QCOMPARE(labelled->details.front(), (std::pair<QString, QString>{QStringLiteral("Label"), QStringLiteral("Munition")}));
        // Naming by offset: the property at a byte of its value, then saved as a new profile.
        const std::function<QByteArray(qint64, qint64)> read = [&save](qint64 offset, qint64 length) { return save.mid(offset, length); };
        const std::atomic_bool cancelled = false;
        gvas->setProfiles({});
        const auto part = gvas->partNameAt(save.size(), read, cancelled, property->end - 1);
        QVERIFY(part);
        QCOMPARE(part->path, key);
        QCOMPARE(part->key, key);
        QVERIFY(part->label.isEmpty());
        QCOMPARE(part->ids.value(QStringLiteral("saveGameClass")), saveClass->value);
        QTemporaryDir dir;
        QString error;
        QVERIFY2(BinaryFormatsPlugin::saveLabel(*gvas, *part, QStringLiteral("Gesundheit"), dir.path(), &error), qPrintable(error));
        QStringList errors;
        BinaryFormatsPlugin::loadProfiles(formats, dir.path(), &errors);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QLatin1Char('\n'))));
        QCOMPARE(gvas->profiles().size(), size_t(1));
        QVERIFY(find(analyze(*gvas, save), QStringLiteral("Gesundheit · ") + property->name, false));
        // Renaming changes that file; an empty name removes it.
        const auto again = gvas->partNameAt(save.size(), read, cancelled, property->end - 1);
        QVERIFY(again && again->profile);
        QCOMPARE(again->label, QStringLiteral("Gesundheit"));
        QVERIFY(BinaryFormatsPlugin::saveLabel(*gvas, *again, QString(), dir.path(), &error));
        BinaryFormatsPlugin::loadProfiles(formats, dir.path(), &errors);
        QCOMPARE(gvas->profiles().size(), size_t(1));
        QVERIFY(gvas->profiles().front().labels.isEmpty());

        // A game's own structures: a switch with "profile" takes the profile's table first.
        QTemporaryDir formatsDir;
        test::writeFile(formatsDir, "rec.json", R"({
            "id": "rec", "name": "Records", "magic": [{"offset": 0, "text": "RECS"}], "profileMatch": ["game"],
            "items": [{"field": "Magic", "type": "char[4]"}, {"field": "Game", "type": "char[4]", "id": "game"},
                      {"repeat": "toEnd", "section": "{kind} record", "labelBy": "kind", "items": [
                        {"field": "Kind", "type": "char[4]", "id": "kind"},
                        {"section": "Value", "size": "4", "rest": "Data", "items": [
                          {"switch": "kind", "profile": "structs", "cases": {"INT_": [{"field": "Number", "type": "i32"}]}}]}]}]})");
        auto recFormats = BinaryFormatsPlugin::loadDescriptions(formatsDir.path(), nullptr);
        DescribedFormat *rec = nullptr;
        for (auto &format : recFormats)
            if (format->formatId() == QLatin1String("rec"))
                rec = format.get();
        QVERIFY(rec);
        const QByteArray records = QByteArray("RECSABCDINT_\x05\0\0\0ITEM\x07\0\x09\0", 24);
        const BinaryStructure builtIn = analyze(*rec, records);
        QVERIFY(find(builtIn, QStringLiteral("Number")));
        QCOMPARE(find(builtIn, QStringLiteral("Data"))->start, qint64(20)); // ITEM is unknown
        rec->setProfiles({*profile(QStringLiteral(R"({"match": {"game": "AB*"}, "labels": {"ITEM": "Inventory slot"},
            "structs": {"ITEM": [{"field": "ItemId", "type": "u16"}, {"field": "Count", "type": "u16"}]}})"))});
        const BinaryStructure own = analyze(*rec, records);
        QVERIFY(!find(own, QStringLiteral("Data")));
        const BinaryRegion *count = find(own, QStringLiteral("Count"));
        QVERIFY(count);
        QCOMPARE(count->value, QStringLiteral("9"));
        QVERIFY(find(own, QStringLiteral("Inventory slot · ITEM record"), false));
    }

    // Text fields get another length with the size fields around them: a nested
    // GVAS string changes its property's size and the sizes of the properties around it.
    void gvasTextGetsANewLength()
    {
        const auto formats = BinaryFormatsPlugin::loadDescriptions({}, nullptr);
        const DescribedFormat *gvas = nullptr;
        for (const auto &format : formats)
            if (format->formatId() == QLatin1String("gvas"))
                gvas = format.get();
        QVERIFY(gvas);
        for (const char *file : {"slot1.sav", "profile.sav"}) {
            const QByteArray save = test::readFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/") + QLatin1String(file));
            QVERIFY(!save.isEmpty());
            const BinaryStructure before = analyze(*gvas, save);
            const auto count = [](const BinaryStructure &s, auto &&test) {
                return std::count_if(s.regions.begin(), s.regions.end(), test);
            };
            const auto isProperty = [](const BinaryRegion &r) { return !r.field && r.name.contains(QLatin1String(": ")); };
            const auto isRaw = [](const BinaryRegion &r) { return r.field && r.name == QLatin1String("Data"); };
            int edited = 0;
            // Every FString that holds a value (not a type or the end marker that steers reading):
            // a longer ASCII text, and one beyond ASCII.
            static const QStringList steering{QStringLiteral("Type"), QStringLiteral("StructName"), QStringLiteral("InnerType"),
                                              QStringLiteral("KeyType"), QStringLiteral("ValueType"), QStringLiteral("EnumName")};
            for (const BinaryRegion &field : before.regions) {
                if (!field.field || !field.type.startsWith(QLatin1String("FString")) || edited >= 40 || steering.contains(field.name)
                    || field.value == QLatin1String("None"))
                    continue;
                QVERIFY(gvas->canEditText(field.type));
                for (const QString &text : {field.value + QStringLiteral("_longer"), QStringLiteral("Ä") + field.value}) {
                    std::vector<BinaryChange> changes;
                    QString error;
                    const std::function<QByteArray(qint64, qint64)> read = [&save](qint64 offset, qint64 length) { return save.mid(offset, length); };
                    const std::atomic_bool cancelled = false;
                    QVERIFY2(gvas->textChanges(save.size(), read, cancelled, field.start, field.end, text, &changes, &error),
                             qPrintable(error));
                    QByteArray changed = save;
                    for (const BinaryChange &change : changes) // from the end backwards
                        changed.replace(change.start, change.end - change.start, change.bytes);
                    const BinaryStructure after = analyze(*gvas, changed);
                    const QString where = QStringLiteral("%1 at %2").arg(QLatin1String(file)).arg(field.start);
                    QVERIFY2(count(after, isProperty) == count(before, isProperty), qPrintable(where));
                    QVERIFY2(count(after, isRaw) == count(before, isRaw), qPrintable(where));
                    const BinaryRegion *now = nullptr;
                    for (const BinaryRegion &region : after.regions)
                        if (region.field && region.start == field.start)
                            now = &region;
                    QVERIFY2(now && now->value == text, qPrintable(where));
                    QCOMPARE(after.regions.back().end, qint64(changed.size()));
                }
                ++edited;
            }
            QVERIFY(edited > 3);
        }
        QVERIFY(!gvas->canEditText(QStringLiteral("Int32 LE")));
    }

    // Metadata formats give the data inspector their entries' name and value.
    void metadataRowsForTheInspector()
    {
        const auto formats = BinaryFormatsPlugin::loadDescriptions({}, nullptr);
        const auto byId = [&](const QString &id) -> const DescribedFormat * {
            for (const auto &format : formats)
                if (format->formatId() == id)
                    return format.get();
            return nullptr;
        };
        // The rows of the part (section or field) that has them, as "label=value|..." lines.
        const auto rows = [](const BinaryStructure &s) {
            QStringList all;
            for (const BinaryRegion &region : s.regions) {
                QStringList row;
                for (const auto &[label, value] : region.details)
                    row << label + QLatin1Char('=') + value;
                if (!row.isEmpty())
                    all << row.join(QLatin1Char('|'));
            }
            return all;
        };
        // ID3v2.3: a title frame and a comment frame (each with its own text, not the one before).
        const auto frame = [](const QByteArray &id, const QByteArray &content) {
            QByteArray f = id;
            const quint32 size = quint32(content.size());
            f += char(size >> 24);
            f += char(size >> 16);
            f += char(size >> 8);
            f += char(size);
            f += QByteArray(2, char(0));
            return f + content;
        };
        const QByteArray frames = frame("TIT2", QByteArray(1, char(0)) + "Hello") + frame("COMM", QByteArray(1, char(0)) + "eng" + QByteArray(1, char(0)) + "nice");
        QByteArray id3 = QByteArray("ID3") + char(3) + char(0) + char(0);
        id3 += char(0);
        id3 += char(0);
        id3 += char((frames.size() >> 7) & 0x7F);
        id3 += char(frames.size() & 0x7F);
        const BinaryStructure mp3 = analyze(*byId(QStringLiteral("mp3")), id3 + frames + QByteArray(64, char(0)));
        const QStringList mp3Rows = rows(mp3);
        QVERIFY2(mp3Rows.contains(QStringLiteral("Frame=TIT2 (title)|Value=Hello")), qPrintable(mp3Rows.join(QLatin1String(" / "))));
        QVERIFY2(mp3Rows.contains(QStringLiteral("Frame=COMM (comment)|Value=nice")), qPrintable(mp3Rows.join(QLatin1String(" / "))));
        // TIFF tags.
        const BinaryStructure tiff = analyze(*byId(QStringLiteral("tiff")), test::readFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/scan.tif")));
        const QStringList tiffRows = rows(tiff);
        QVERIFY2(std::any_of(tiffRows.begin(), tiffRows.end(), [](const QString &row) {
                     return row.startsWith(QLatin1String("Tag=ImageWidth|Type=")) && row.contains(QLatin1String("|Value="));
                 }),
                 qPrintable(tiffRows.join(QLatin1String(" / "))));
        // Vorbis comments in FLAC.
        const QStringList flacRows = rows(analyze(*byId(QStringLiteral("flac")), test::readFile(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/song.flac"))));
        QVERIFY2(std::any_of(flacRows.begin(), flacRows.end(), [](const QString &row) { return row.startsWith(QLatin1String("Comment=")); }),
                 qPrintable(flacRows.join(QLatin1String(" / "))));
        // PNG text.
        QImage image(4, 4, QImage::Format_RGB32);
        image.fill(Qt::blue);
        image.setText(QStringLiteral("Author"), QStringLiteral("Patrick"));
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        QVERIFY(image.save(&buffer, "PNG"));
        const QStringList pngRows = rows(analyze(*byId(QStringLiteral("png")), png));
        QVERIFY2(pngRows.contains(QStringLiteral("Keyword=Author|Text=Patrick")), qPrintable(pngRows.join(QLatin1String(" / "))));
    }

    void analysisForTheViews()
    {
        qint64 date = 0;
        Document document;
        document.insert(0, jpeg(&date));
        const JpegFormat format;
        BinaryAnalysis analysis(&document);
        QSignalSpy changed(&analysis, &BinaryAnalysis::changed);
        analysis.setFormat(const_cast<JpegFormat *>(&format));
        QTRY_VERIFY(analysis.structure());
        const int field = analysis.fieldAt(date + 3);
        QVERIFY(field >= 0);
        QCOMPARE(analysis.structure()->regions[size_t(field)].start, date);
        QCOMPARE(analysis.categoryOf(field), BinaryCategory::Metadata);
        QCOMPARE(analysis.describe(date + 3),
                 QStringLiteral("APP1 Exif › DateTimeOriginal = 2023:11:30 21:18:29 (ASCII[20])"));
        // The segments cover the date with the EXIF segment's color.
        bool covered = false;
        for (const auto &segment : analysis.segmentsIn(date, date + 20))
            covered = covered || (segment.start <= date && segment.end >= date + 20 && segment.category == BinaryCategory::Metadata);
        QVERIFY(covered);
        // Edits start a new analysis.
        const int before = int(changed.size());
        document.replace(date, 4, "2024");
        QTRY_VERIFY(int(changed.size()) > before);
        QTRY_VERIFY(analysis.describe(date + 3).contains(QStringLiteral("2024:11:30")));
    }

    // Structures and 010 templates over the bytes: a layer above the format whose
    // parts win at the caret and paint over the format's; also without any format.
    void structureOverlaysWinOverTheFormat()
    {
        qint64 date = 0;
        Document document;
        document.insert(0, jpeg(&date));
        const JpegFormat format;
        BinaryAnalysis analysis(&document);
        analysis.setFormat(const_cast<JpegFormat *>(&format));
        QTRY_VERIFY(analysis.structure() && !analysis.isPending());
        const size_t formatParts = analysis.structure()->regions.size();

        BinaryAnalysis::Overlay overlay;
        overlay.program = BinaryTemplate::parse(QStringLiteral("struct STAMP { char year[4]; char colon; char month[2]; };"),
                                                QStringLiteral("stamp.h"));
        QVERIFY(overlay.program);
        overlay.options.start = date;
        overlay.options.type = QStringLiteral("STAMP");
        overlay.label = QStringLiteral("STAMP @ date");
        analysis.setOverlays({overlay});
        QTRY_VERIFY(!analysis.isPending() && analysis.overlayStatus().size() == 1);
        QVERIFY(analysis.overlayStatus().front().error.isEmpty());
        QVERIFY(analysis.structure()->regions.size() > formatParts);
        const int field = analysis.fieldAt(date + 1);
        QVERIFY(analysis.isOverlayRegion(field));
        QCOMPARE(analysis.structure()->regions[size_t(field)].name, QStringLiteral("year"));
        QCOMPARE(analysis.describe(date + 1), QStringLiteral("STAMP @ date › STAMP › year = 2023 (char[4])"));
        QVERIFY(analysis.isOverlayRegion(analysis.sectionAt(date + 1)));
        // The format's parts are still there outside the structure.
        QVERIFY(!analysis.isOverlayRegion(analysis.fieldAt(date + 12)));
        bool data = false;
        for (const auto &segment : analysis.segmentsIn(date, date + 7)) {
            QVERIFY(segment.category == BinaryCategory::Data || segment.start >= date + 7 || segment.end <= date);
            data = data || segment.category == BinaryCategory::Data;
        }
        QVERIFY(data);
        // Errors are reported with the line; the parts read before stay.
        overlay.program = BinaryTemplate::parse(QStringLiteral("uchar a;\nFrobnicate();"), QStringLiteral("bad.bt"));
        overlay.options = {};
        analysis.setOverlays({overlay});
        QTRY_VERIFY(!analysis.isPending() && analysis.overlayStatus().size() == 1);
        QCOMPARE(analysis.overlayStatus().front().errorLine, 2);
        // Without a format.
        analysis.setFormat(nullptr);
        QTRY_VERIFY(!analysis.isPending() && analysis.structure());
        QVERIFY(analysis.isOverlayRegion(analysis.fieldAt(0)));
        analysis.setOverlays({});
        QTRY_VERIFY(!analysis.structure());
    }

    // The Apply Structure dialog: the text is read as it is typed, its types offered.
    void structureDialogReadsWhatIsTyped()
    {
        QTemporaryDir dir;
        AppliedStructure preset;
        preset.offset = 0x40;
        StructureDialog dialog(dir.filePath(QStringLiteral("structs")), preset);
        auto *text = dialog.findChild<QPlainTextEdit *>(QStringLiteral("structureText"));
        auto *type = dialog.findChild<QComboBox *>(QStringLiteral("structureType"));
        auto *status = dialog.findChild<QLabel *>(QStringLiteral("structureStatus"));
        auto *ok = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        QVERIFY(text && type && status && ok);
        QVERIFY(!ok->isEnabled());
        text->setPlainText(QStringLiteral("struct A { int x; };\nstruct B {\n  char c\n};"));
        QTRY_VERIFY(status->text().contains(QLatin1String("line 4")));
        QVERIFY(!ok->isEnabled());
        text->setPlainText(QStringLiteral("struct A { int x; };\nstruct B { char c; };"));
        QTRY_VERIFY(ok->isEnabled());
        QCOMPARE(type->count(), 3); // the whole template, A, B
        QCOMPARE(type->currentText(), QStringLiteral("A"));
        type->setCurrentIndex(2);
        const AppliedStructure chosen = dialog.structure();
        QCOMPARE(chosen.type, QStringLiteral("B"));
        QCOMPARE(chosen.offset, 0x40);
        QVERIFY(chosen.file.isEmpty());
        QVERIFY(chosen.text.contains(QLatin1String("struct B")));
    }

    // Large files piece by piece: what the views show outside the window is
    // analyzed a moment later; scrolling inside it starts nothing.
    void analysisFollowsTheShownPiece()
    {
        QTemporaryDir dir;
        test::writeFile(dir, "many.json", R"({
            "id": "many", "name": "Many", "magic": [{"offset": 0, "text": "MANY"}],
            "items": [{"field": "Magic", "type": "char[4]"},
                      {"section": "Values", "size": "rest", "items": [
                        {"repeat": "toEnd", "section": "Pair", "items": [{"field": "A", "type": "u8"}, {"field": "B", "type": "u8"}]}]}]})");
        auto formats = BinaryFormatsPlugin::loadDescriptions(dir.path(), nullptr);
        DescribedFormat *many = nullptr;
        for (auto &format : formats)
            if (format->formatId() == QLatin1String("many"))
                many = format.get();
        QVERIFY(many);
        Document document;
        document.insert(0, "MANY" + QByteArray(300000, char(1)));
        BinaryAnalysis analysis(&document);
        analysis.setFormat(many);
        QTRY_VERIFY_WITH_TIMEOUT(analysis.structure() && !analysis.isPending(), 60000); // Debug builds are slow
        QVERIFY(analysis.isWindowed());
        QCOMPARE(analysis.windowStart(), qint64(0));
        const qint64 end = analysis.windowEnd();
        QVERIFY(end > 4 && end < 300004);
        analysis.show(100, 200); // inside: nothing to do
        QVERIFY(!analysis.isPending());
        analysis.show(250000, 250100);
        QVERIFY(analysis.isPending());
        QTRY_VERIFY_WITH_TIMEOUT(!analysis.isPending() && analysis.windowStart() <= 250000 && analysis.windowEnd() >= 250100, 60000);
        const int field = analysis.fieldAt(250001);
        QVERIFY(field >= 0);
        QCOMPARE(analysis.structure()->regions[size_t(field)].name, QStringLiteral("B"));
        QVERIFY(analysis.describe(10).startsWith(QLatin1String("Not analyzed yet")));
        // Back to the start.
        analysis.show(0, 100);
        QTRY_VERIFY_WITH_TIMEOUT(!analysis.isPending() && analysis.windowStart() == 0, 60000);
        QCOMPARE(analysis.describe(0), QStringLiteral("Magic = MANY (ASCII[4])"));
    }

    void windowColorsAndDescribesBinaryFiles()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        qint64 date = 0;
        window.openFiles({test::writeFile(dir, "photo.jpg", jpeg(&date))});
        DocumentPage *page = window.currentPage();
        QVERIFY(page->binary());
        QTRY_VERIFY(page->binary()->structure());
        QCOMPARE(window.findChild<QLabel *>("formatLabel")->text(), QStringLiteral("JPEG"));
        page->hex()->setSelection(date + 2, date + 2);
        QTRY_VERIFY(window.findChild<QToolButton *>("structurePath")->text().contains(QStringLiteral("DateTimeOriginal = 2023")));
        // A text file has none.
        window.openFiles({test::writeFile(dir, "notes.txt", "text\n")});
        QVERIFY(!window.currentPage()->binary() || !window.currentPage()->binary()->format());
    }

    // Edit > Byte Operations and Search > Find Values / Structure Path.
    void byteOperationsAndValueSearchInTheWindow()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        QByteArray data(64, '\0');
        data.replace(8, 4, QByteArray("\x2A\x00\x00\x00", 4));
        window.openFiles({test::writeFile(dir, "data.bin", data)});
        DocumentPage *page = window.currentPage();
        QVERIFY(page->hex() && page->hexShown());
        Document *document = page->editor()->document();

        // XOR the first four bytes with 0xFF through the dialog: one undo step.
        page->hex()->setSelection(0, 4);
        QTimer::singleShot(0, [] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            auto *op = dialog->findChild<QComboBox *>("byteOperation");
            op->setCurrentIndex(op->findText("XOR"));
            dialog->findChild<QLineEdit *>("byteOperand")->setText("0xFF");
            dialog->accept();
        });
        window.findChild<QAction *>("byteOperations")->trigger();
        QCOMPARE(document->read(0, 5), QByteArray("\xFF\xFF\xFF\xFF\x00", 5));
        document->undo();
        QCOMPARE(document->read(0, 4), QByteArray(4, '\0'));
        // Insert bytes at the caret.
        page->hex()->setSelection(2, 2);
        QTimer::singleShot(0, [] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            auto *op = dialog->findChild<QComboBox *>("byteOperation");
            op->setCurrentIndex(op->count() - 1); // insert
            dialog->findChild<QLineEdit *>("bytePattern")->setText("AB CD");
            dialog->findChild<QSpinBox *>("byteCount")->setValue(3);
            dialog->accept();
        });
        window.findChild<QAction *>("byteOperations")->trigger();
        QCOMPARE(document->size(), qint64(67));
        QCOMPARE(document->read(2, 3), QByteArray("\xAB\xCD\xAB"));
        document->undo();

        // A value: found, and a double-click selects it.
        window.findChild<QAction *>("findValues")->trigger();
        auto *panel = window.findChild<ValueSearchPanel *>();
        QVERIFY(panel);
        panel->valueEdit()->setText("42");
        panel->search();
        QTRY_VERIFY(!panel->isSearching() && panel->results()->topLevelItemCount() == 1);
        QCOMPARE(panel->results()->topLevelItem(0)->text(0), QStringLiteral("0x00000008"));
        emit panel->results()->itemActivated(panel->results()->topLevelItem(0), 0);
        QCOMPARE(page->editor()->selectionStart(), 8);
        QCOMPARE(page->editor()->selectionEnd(), 12);
        panel->valueEdit()->setText("x");
        panel->search();
        QVERIFY(!panel->summary()->text().isEmpty());
        QCOMPARE(panel->results()->topLevelItemCount(), 0);

        // A structure path over an applied template.
        window.openFiles({QStringLiteral(WPLUS_TEST_ASSETS_DIR "/archives/mixed.zip")});
        DocumentPage *zip = window.currentPage();
        AppliedStructure structure;
        structure.file = QStringLiteral(WPLUS_TEST_ASSETS_DIR "/templates/ZIP.bt");
        QString message;
        QVERIFY2(window.applyStructure(zip, structure, &message), qPrintable(message));
        QTRY_VERIFY(zip->binary() && zip->binary()->overlayStatus().size() == 1);
        QTRY_COMPARE(panel->view(), zip->editor());
        panel->setMode(ValueSearchPanel::Mode::Path);
        panel->pathEdit()->setText("//file[method='DEFLATED']/name");
        panel->search();
        QTRY_VERIFY(!panel->isSearching() && panel->results()->topLevelItemCount() == 3);
        QCOMPARE(panel->results()->topLevelItem(0)->text(1), QStringLiteral("docs/manual.txt"));
        QVERIFY(panel->results()->topLevelItem(0)->text(2).endsWith(QLatin1String("/file[2]/name")));
    }

    // File > Import / Export Intel HEX, S-Records, Base64.
    void binaryTextImportAndExport()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        const QByteArray hexText = ":10010000214601360121470136007EFE09D2190140\n:00000001FF\n";
        EditorView *view = window.importBinaryText(test::writeFile(dir, "firmware.hex", hexText));
        QVERIFY(view);
        QCOMPARE(view->document()->read(0, 16), QByteArray::fromHex("214601360121470136007EFE09D21901"));
        QCOMPARE(view->document()->displayName(), QStringLiteral("firmware.bin"));
        QVERIFY(window.currentPage()->hexShown());
        QVERIFY(window.statusBar()->currentMessage().contains(QLatin1String("0x100")));
        // Back as Intel HEX at the same address, then the selection as S-Records at its offset.
        BinaryTextExport choice;
        choice.options.address = 0x100;
        const QString out = dir.filePath("out.hex");
        QVERIFY(window.exportBinaryText(out, &choice));
        QFile written(out);
        QVERIFY(written.open(QIODevice::ReadOnly));
        QCOMPARE(written.readAll(), hexText);
        view->setSelection(4, 8);
        choice.kind = BinaryText::Kind::SRecord;
        choice.selectionOnly = true;
        choice.options.address = 4;
        QVERIFY(window.exportBinaryText(dir.filePath("part.s19"), &choice));
        QFile part(dir.filePath("part.s19"));
        QVERIFY(part.open(QIODevice::ReadOnly));
        const BinaryText::Decoded decoded = BinaryText::decode(BinaryText::Kind::SRecord, part.readAll());
        QCOMPARE(decoded.address, quint64(4));
        QCOMPARE(decoded.bytes, QByteArray::fromHex("01214701"));
        QCOMPARE(decoded.header, QByteArray("firmware.bin"));
        // Not one of them: no document, a message.
        const int tabs = window.findChildren<DocumentPage *>().size();
        QVERIFY(!window.importBinaryText(test::writeFile(dir, "notes.txt", "Just some words.\n")));
        QCOMPARE(window.findChildren<DocumentPage *>().size(), tabs);
        QVERIFY(!window.importBinaryText(test::writeFile(dir, "bad.hex", ":0100000041BF\n")));
        QVERIFY(window.statusBar()->currentMessage().contains(QLatin1String("line 1")));
        // The dialog takes the selection's offset as the address.
        BinaryTextDialog dialog(100, 4, 0x20, nullptr);
        QCOMPARE(dialog.choice().options.address, quint64(0x20));
        QVERIFY(dialog.choice().selectionOnly);
    }

    // Tools > Calculator, F8 and Shift+F8.
    void calculatorInTheWindow()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "data.bin", QByteArray::fromHex("341200000000000000"))});
        DocumentPage *page = window.currentPage();
        QVERIFY(page->hexShown());
        Document *document = page->editor()->document();
        page->hex()->setSelection(0, 2);
        auto *toCalculator = window.findChild<QAction *>("selectionToCalculator");
        QCOMPARE(toCalculator->shortcut(), QKeySequence(Qt::Key_F8));
        toCalculator->trigger();
        auto *panel = window.findChild<CalculatorPanel *>();
        QVERIFY(panel);
        QCOMPARE(panel->input()->text(), QStringLiteral("0x1234")); // little endian
        QCOMPARE(panel->width(), 16);
        QCOMPARE(panel->results()->topLevelItem(0)->text(1), QStringLiteral("0x1234"));
        panel->input()->setText("sel + 1");
        QCOMPARE(panel->results()->topLevelItem(1)->text(1), QStringLiteral("4661"));
        panel->evaluate(true);
        QCOMPARE(panel->history()->count(), 1);
        panel->input()->setText("ans * 2");
        QCOMPARE(panel->results()->topLevelItem(1)->text(1), QStringLiteral("9322"));
        panel->input()->setText("x = 5");
        panel->evaluate(true);
        panel->input()->setText("x * ReadUShort(0)");
        QCOMPARE(panel->results()->topLevelItem(1)->text(1), QStringLiteral("23300"));
        if (const QString shot = qEnvironmentVariable("WPLUS_SCREENSHOT_CALCULATOR"); !shot.isEmpty()) {
            panel->resize(380, 620);
            panel->grab().save(shot);
        }
        panel->input()->setText("1 +");
        QVERIFY(!panel->message()->text().isEmpty());
        QVERIFY(panel->results()->topLevelItem(0)->text(1).isEmpty());
        // Go to the result; insert its bytes at the caret.
        panel->input()->setText("selStart + 3");
        QCOMPARE(panel->results()->topLevelItem(1)->text(1), QStringLiteral("3"));
        panel->findChild<QPushButton *>("calculatorGoTo")->click();
        QCOMPARE(page->hex()->selectionStart(), 3);
        page->hex()->setSelection(8, 8);
        panel->input()->setText("0xABCD");
        panel->findChild<QPushButton *>("calculatorInsert")->click();
        QCOMPARE(document->size(), qint64(11));
        QCOMPARE(document->read(8, 2), QByteArray::fromHex("CDAB"));

        // In text: F8 takes the selected expression, Shift+F8 replaces it with the result.
        window.openFiles({test::writeFile(dir, "notes.txt", "size = 0x400 * 3;\n")});
        EditorView *view = window.currentEditor();
        view->setSelection(7, 16);
        toCalculator->trigger();
        QCOMPARE(panel->input()->text(), QStringLiteral("0x400 * 3"));
        QCOMPARE(panel->results()->topLevelItem(1)->text(1), QStringLiteral("3072"));
        window.findChild<QAction *>("calculateSelection")->trigger();
        QCOMPARE(view->document()->read(0, view->document()->size()), QByteArray("size = 0xC00;\n"));
    }

    // View > Histogram.
    void histogramInTheWindow()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        QByteArray data;
        for (int i = 0; i < 4000; ++i)
            data += char(i % 7 == 0 ? 0 : 'A' + i % 26);
        data[100] = char(0xFF);
        data[3000] = char(0xFF);
        window.openFiles({test::writeFile(dir, "data.bin", data)});
        DocumentPage *page = window.currentPage();
        window.findChild<QAction *>("histogramPanel")->trigger();
        auto *panel = window.findChild<HistogramPanel *>();
        QVERIFY(panel);
        QTRY_VERIFY(!panel->isCounting() && panel->histogram().total == data.size());
        QCOMPARE(panel->histogram().counts[0xFF], 2);
        QCOMPARE(panel->histogram().distinct(), 28); // 0x00, A-Z, 0xFF
        QVERIFY(panel->summary()->text().contains(QLatin1String("28 different values")));
        QCOMPARE(panel->table()->topLevelItem(0)->text(0), QStringLiteral("0x00")); // sorted by count
        if (const QString shot = qEnvironmentVariable("WPLUS_SCREENSHOT_HISTOGRAM"); !shot.isEmpty()) {
            panel->resize(380, 620);
            panel->grab().save(shot);
        }
        // The next 0xFF after the selection, then around to the first.
        page->editor()->setSelection(200, 200);
        panel->findNext(0xFF);
        QTRY_COMPARE(page->editor()->selectionStart(), 3000);
        panel->findNext(0xFF);
        QTRY_COMPARE(page->editor()->selectionStart(), 100);
        // Only the selection.
        page->editor()->setSelection(0, 10);
        panel->findChild<QCheckBox *>("histogramSelection")->setChecked(true);
        QTRY_VERIFY(!panel->isCounting() && panel->histogram().total == 10);
        panel->findChild<QCheckBox *>("histogramHideZero")->setChecked(true);
        int shown = 0;
        for (int i = 0; i < panel->table()->topLevelItemCount(); ++i)
            shown += panel->table()->topLevelItem(i)->isHidden() ? 0 : 1;
        QCOMPARE(shown, panel->histogram().distinct());
    }

    // Search > YARA Rules: rules from an open document run over another tab; matches
    // select bytes, problems go to the rules, the editor marks them; rules from a file.
    void disassemblyInTheWindow()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        QFile source(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/disassembly/calls32.exe"));
        QVERIFY(source.open(QIODevice::ReadOnly));
        window.openFiles({test::writeFile(dir, "calls32.exe", source.readAll())});
        DocumentPage *page = window.currentPage();
        EditorView *editor = page->editor();
        editor->setSelection(0x200, 0x200); // the entry point, start of .text

        window.findChild<QAction *>("disassemblyPanel")->trigger();
        auto *panel = window.findChild<DisassemblyPanel *>();
        QVERIFY(panel);
        QCOMPARE(panel->view(), editor);
        QTRY_VERIFY(!panel->isWorking() && !panel->model()->isEmpty());
        DisassemblyModel *model = panel->model();
        const auto text = [model](int row, int column) {
            return model->data(model->index(row, column), Qt::DisplayRole).toString();
        };
        const auto rowWith = [&](const QString &instruction) {
            for (int row = 0; row < model->rowCount(); ++row)
                if (text(row, DisassemblyModel::Instruction) == instruction)
                    return row;
            return -1;
        };
        QCOMPARE(panel->summary()->text(), DisassemblyPanel::tr("%n instruction(s) in %1, %2-bit", nullptr, 27)
                                               .arg(QStringLiteral(".text (0x401000-0x401033)")).arg(32));
        QCOMPARE(text(0, DisassemblyModel::Address), QStringLiteral("entry:")); // a label row over the whole width
        QVERIFY(panel->list()->isFirstColumnSpanned(0, {}));
        QCOMPARE(text(1, DisassemblyModel::Address), QStringLiteral("00401000"));
        QCOMPARE(text(1, DisassemblyModel::Instruction), QStringLiteral("push ebp"));
        QCOMPARE(text(1, DisassemblyModel::Bytes), QStringLiteral("55"));
        QCOMPARE(panel->list()->currentIndex().row(), 1); // the caret's instruction
        // names and strings: the string pushed, the imported function, the exported one
        const int push = rowWith(QStringLiteral("push 0x402000"));
        QVERIFY(push > 0);
        QCOMPARE(text(push, DisassemblyModel::Comment), QStringLiteral("\"Hello, disassembly\""));
        const int callImport = rowWith(QStringLiteral("call dword ptr [0x403034]"));
        QVERIFY(callImport > 0);
        QCOMPARE(text(callImport, DisassemblyModel::Comment), QStringLiteral("KERNEL32.dll!CreateFileW"));
        const int callHelper = rowWith(QStringLiteral("call Helper"));
        QVERIFY(callHelper > 0);
        int helperLabel = -1;
        for (int row = 0; row < model->rowCount(); ++row)
            if (text(row, DisassemblyModel::Address) == QLatin1String("Helper:"))
                helperLabel = row;
        QVERIFY(helperLabel > callHelper);
        // padding int3: one empty row after the last
        QCOMPARE(model->row(helperLabel - 1).kind, DisassemblyModel::Kind::Gap);
        QCOMPARE(model->row(helperLabel - 2).flow, X86::Flow::Stop);
        QCOMPARE(model->row(helperLabel - 3).flow, X86::Flow::Stop);
        // an empty row after the endless jmp and after ret
        const int jump = rowWith(QStringLiteral("jmp 0x401017"));
        QCOMPARE(model->row(jump + 1).kind, DisassemblyModel::Kind::Gap);
        QCOMPARE(model->lineText(push), QStringLiteral("00401003  68 00 20 40 00") + QString(10, QLatin1Char(' '))
                                            + QStringLiteral("push 0x402000  ; \"Hello, disassembly\""));

        // Moving in the list selects the bytes.
        panel->list()->setCurrentIndex(model->index(push, 0));
        QCOMPARE(editor->selectionStart(), 0x203);
        QCOMPARE(editor->selectionEnd(), 0x208);
        // Enter follows the call, Back returns.
        QVERIFY(panel->followTarget(callHelper));
        QTRY_COMPARE(editor->selectionStart(), 0x230);
        QCOMPARE(text(panel->list()->currentIndex().row(), DisassemblyModel::Instruction), QStringLiteral("xor eax, eax"));
        panel->goBack();
        QTRY_COMPARE(editor->selectionStart(), 0x208);
        QCOMPARE(panel->list()->currentIndex().row(), callHelper);
        // A string: the hex view goes there and the listing follows (.rdata is no code).
        QVERIFY(panel->followTarget(push));
        QTRY_COMPARE(editor->selectionStart(), 0x400);
        QTRY_VERIFY(!panel->isWorking() && panel->summary()->text().contains(QLatin1String("(not marked as code)")));
        QVERIFY(panel->summary()->text().contains(QLatin1String(".rdata")));

        // Disassemble Here in the middle of an instruction starts one there.
        window.showDisassemblyPanel(true, 0x202);
        QTRY_VERIFY(!panel->isWorking() && model->rowOf(0x202) >= 0 && model->offsetAt(model->rowOf(0x202)) == 0x202);
        QCOMPARE(text(panel->list()->currentIndex().row(), DisassemblyModel::Instruction), QStringLiteral("in eax, 0x68"));
        // The caret of the hex view: the listing follows.
        editor->setSelection(0x230, 0x230);
        QTRY_COMPARE(text(panel->list()->currentIndex().row(), DisassemblyModel::Instruction), QStringLiteral("xor eax, eax"));
        // Another mode.
        panel->modeBox()->setCurrentIndex(3);
        QTRY_VERIFY(!panel->isWorking() && text(1, DisassemblyModel::Instruction) == QLatin1String("push rbp"));
        panel->modeBox()->setCurrentIndex(0);
        QTRY_VERIFY(!panel->isWorking() && text(1, DisassemblyModel::Instruction) == QLatin1String("push ebp"));
        // Labels the user loads win over the program's names.
        QString message;
        QVERIFY(window.loadLabels(test::writeFile(dir, "labels.txt", "00401000 T Start\n"), &message));
        QTRY_VERIFY(!panel->isWorking() && text(0, DisassemblyModel::Address) == QLatin1String("Start:"));
        if (const QString shot = qEnvironmentVariable("WPLUS_SCREENSHOT_DISASSEMBLY"); !shot.isEmpty()) {
            panel->resize(620, 520);
            panel->grab().save(shot);
        }
        // Hidden: no document, no work.
        window.findChild<QAction *>("disassemblyPanel")->trigger();
        QVERIFY(!panel->view());
    }

    void yaraInTheWindow()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        QByteArray data(3000, '\0');
        data.replace(100, 14, "MALWARE-MARKER");
        data.replace(2000, 14, "MALWARE-MARKER");
        data.replace(0, 2, "MZ");
        const QByteArray rules = "rule Marker : demo\n{\n    meta:\n        author = \"tests\"\n    strings:\n"
                                 "        $m = \"MALWARE-MARKER\"\n        $mz = { 4D 5A }\n"
                                 "    condition:\n        #m == 2 and $mz at 0\n}\n"
                                 "rule NotHere { condition: filesize > 1MB }\n"
                                 "rule Broken { condition: $missing }\n";
        window.openFiles({test::writeFile(dir, "data.bin", data), test::writeFile(dir, "rules.yar", rules)});
        DocumentPage *rulesPage = window.currentPage();
        QVERIFY(rulesPage->editor()->document()->filePath().endsWith(QLatin1String("rules.yar")));
        // The editor marks the problem of the rules.
        rulesPage->editor()->structure()->analyzeNow();
        QTRY_VERIFY(rulesPage->editor()->structure()->tree() && !rulesPage->editor()->structure()->tree()->errors.empty());
        const SyntaxError &error = rulesPage->editor()->structure()->tree()->errors.front();
        QCOMPARE(rules.mid(error.offset, error.length), QByteArray("$missing"));
        QVERIFY(error.message.contains(QLatin1String("not defined")));

        window.findChild<QAction *>("yaraRules")->trigger();
        auto *panel = window.findChild<YaraPanel *>();
        QVERIFY(panel);
        QCOMPARE(panel->rulesBox()->currentText(), QStringLiteral("rules.yar (open)"));
        QVERIFY(!panel->view()); // the rules tab is not scanned
        window.openFiles({dir.filePath("data.bin")}); // to the data tab
        DocumentPage *dataPage = window.currentPage();
        QCOMPARE(panel->view(), dataPage->editor());
        QCOMPARE(panel->rulesBox()->currentText(), QStringLiteral("rules.yar (open)"));
        panel->scan();
        QTRY_VERIFY(!panel->isScanning() && !panel->result().rules.isEmpty());
        QCOMPARE(panel->result().rules.size(), 2);
        QVERIFY(panel->result().rules[0].matched);
        QVERIFY(!panel->result().rules[1].matched);
        QVERIFY2(panel->summary()->text().startsWith(QLatin1String("1 of 2 rules match")), qPrintable(panel->summary()->text()));
        QCOMPARE(panel->problems().size(), 1);
        // The tree: problems first, then the matching rule (not the others).
        QCOMPARE(panel->tree()->topLevelItemCount(), 2);
        QTreeWidgetItem *problems = panel->tree()->topLevelItem(0);
        QCOMPARE(problems->child(0)->text(0), QStringLiteral("Line 12: The string $missing is not defined."));
        QTreeWidgetItem *rule = panel->tree()->topLevelItem(1);
        QCOMPARE(rule->text(0), QStringLiteral("Marker  [demo]"));
        QCOMPARE(rule->text(1), QStringLiteral("3"));
        QTreeWidgetItem *second = rule->child(0)->child(1);
        QCOMPARE(second->text(0), QStringLiteral("0x7D0"));
        QVERIFY(second->text(2).contains(QLatin1String("MALWARE-MARKER")));
        if (const QString shot = qEnvironmentVariable("WPLUS_SCREENSHOT_YARA"); !shot.isEmpty()) {
            panel->resize(420, 520);
            panel->grab().save(shot);
        }
        emit panel->tree()->itemActivated(second, 0);
        QCOMPARE(window.currentPage(), dataPage);
        QCOMPARE(dataPage->editor()->selectionStart(), 2000);
        QCOMPARE(dataPage->editor()->selectionEnd(), 2014);
        // Not matching rules on request.
        panel->findChild<QCheckBox *>("yaraShowAll")->setChecked(true);
        QCOMPARE(panel->tree()->topLevelItemCount(), 3);
        // Highlight all matches (the fifth color).
        panel->findChild<QPushButton *>("yaraHighlight")->click();
        QCOMPARE(dataPage->editor()->document()->marks()->highlights().size(), size_t(3));
        QCOMPARE(dataPage->editor()->document()->marks()->highlights().front().style, 4);
        // A problem goes to its place in the rules.
        emit panel->tree()->itemActivated(panel->tree()->topLevelItem(0)->child(0), 0); // the tree was filled again
        QCOMPARE(window.currentPage(), rulesPage);
        QCOMPARE(rulesPage->editor()->caretPosition(), error.offset);
        QCOMPARE(panel->view(), dataPage->editor()); // still the scanned document
        // Unsaved changes of the rules count; a rules file that is not open.
        window.openFiles({dir.filePath("data.bin")});
        const QString other = test::writeFile(dir, "other.yara", "rule Big { condition: filesize > 2000 }");
        panel->selectRulesFile(other);
        QCOMPARE(panel->rulesBox()->currentText(), QStringLiteral("other.yara"));
        QCOMPARE(settings.storage().value("yara/recentFiles").toStringList(), QStringList{QFileInfo(other).absoluteFilePath()});
        panel->scan();
        QTRY_VERIFY(!panel->isScanning() && !panel->result().rules.isEmpty());
        QCOMPARE(panel->result().rules.front().name, QStringLiteral("Big"));
        QVERIFY(panel->result().rules.front().matched);
    }

    // Writes a picture to $WPLUS_SCREENSHOT (for looking at it by hand).
    void screenshot()
    {
        const QString target = qEnvironmentVariable("WPLUS_SCREENSHOT");
        if (target.isEmpty())
            QSKIP("WPLUS_SCREENSHOT is not set");
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.resize(1200, 520);
        qint64 date = 0;
        window.openFiles({test::writeFile(dir, "photo.jpg", jpeg(&date))});
        DocumentPage *page = window.currentPage();
        QTRY_VERIFY(page->binary()->structure());
        page->setMode(DocumentPage::Mode::Split);
        page->hex()->setSelection(date + 2, date + 2);
        window.show();
        QTest::qWait(300);
        QVERIFY(window.grab().save(target));
        page->editor()->setSelection(0, 0);
        QTest::qWait(100);
        QVERIFY(page->editor()->grab().save(target + QStringLiteral(".text.png")));
    }
};

QTEST_MAIN(TestBinaryFormats)
#include "tst_binaryformats.moc"
