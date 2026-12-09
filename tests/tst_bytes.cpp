// The byte helpers of the hex view: data inspector values, offsets typed by the
// user, bytes as text.

#include "core/ByteInspector.h"
#include "core/BytePatches.h"
#include "core/Document.h"
#include "core/ExecutableMap.h"
#include "core/PieceTable.h"
#include "core/ProgramSymbols.h"
#include "core/StringScan.h"
#include "core/Entropy.h"

#include <QtTest>

using namespace wplus;

namespace {

QString valueOf(const QByteArray &bytes, InspectorType type, ByteOrder order = ByteOrder::Little)
{
    for (const InspectedValue &value : inspectBytes(bytes, order)) {
        if (value.type == type)
            return value.value.value_or(QStringLiteral("(none)"));
    }
    return QStringLiteral("(missing)");
}

} // namespace

class TestBytes : public QObject
{
    Q_OBJECT

private slots:
    // Values typed in the data inspector (2026-11-14).
    void typedValuesBecomeBytes()
    {
        QCOMPARE(encodeValue(InspectorType::Int32, QStringLiteral("4"), ByteOrder::Little), QByteArray::fromHex("04000000"));
        QCOMPARE(encodeValue(InspectorType::Int32, QStringLiteral("4"), ByteOrder::Big), QByteArray::fromHex("00000004"));
        QCOMPARE(encodeValue(InspectorType::Int16, QStringLiteral("-2"), ByteOrder::Little), QByteArray::fromHex("FEFF"));
        QCOMPARE(encodeValue(InspectorType::UInt16, QStringLiteral("0xBEEF"), ByteOrder::Big), QByteArray::fromHex("BEEF"));
        QCOMPARE(encodeValue(InspectorType::UInt64, QStringLiteral("18446744073709551615"), ByteOrder::Little),
                 QByteArray::fromHex("FFFFFFFFFFFFFFFF"));
        QCOMPARE(encodeValue(InspectorType::Int64, QStringLiteral("-1"), ByteOrder::Little), QByteArray::fromHex("FFFFFFFFFFFFFFFF"));
        QCOMPARE(encodeValue(InspectorType::Float32, QStringLiteral("1"), ByteOrder::Little), QByteArray::fromHex("0000803F"));
        QCOMPARE(encodeValue(InspectorType::Float32, QStringLiteral("1,5"), ByteOrder::Little), QByteArray::fromHex("0000C03F"));
        QCOMPARE(encodeValue(InspectorType::Float64, QStringLiteral("1.5"), ByteOrder::Big), QByteArray::fromHex("3FF8000000000000"));
        // Out of range or no number.
        QVERIFY(!encodeValue(InspectorType::UInt8, QStringLiteral("256"), ByteOrder::Little));
        QVERIFY(!encodeValue(InspectorType::Int8, QStringLiteral("128"), ByteOrder::Little));
        QVERIFY(encodeValue(InspectorType::Int8, QStringLiteral("-128"), ByteOrder::Little));
        QVERIFY(!encodeValue(InspectorType::UInt16, QStringLiteral("-1"), ByteOrder::Little));
        QVERIFY(!encodeValue(InspectorType::UInt16, QStringLiteral("0x10000"), ByteOrder::Little));
        QVERIFY(!encodeValue(InspectorType::Float32, QStringLiteral("1e300"), ByteOrder::Little));
        QVERIFY(!encodeValue(InspectorType::Int32, QStringLiteral(""), ByteOrder::Little));
        QVERIFY(!encodeValue(InspectorType::Ascii, QStringLiteral("A"), ByteOrder::Little)); // no number type
        // And back: what is written reads as typed.
        const std::vector<InspectedValue> values = inspectBytes(*encodeValue(InspectorType::Int32, QStringLiteral("-7"), ByteOrder::Big), ByteOrder::Big);
        for (const InspectedValue &v : values)
            if (v.type == InspectorType::Int32)
                QCOMPARE(*v.value, QStringLiteral("-7"));
    }

    void integers()
    {
        const QByteArray bytes = QByteArray::fromHex("FEFF0000000000F0");
        QCOMPARE(valueOf(bytes, InspectorType::Int8), QStringLiteral("-2"));
        QCOMPARE(valueOf(bytes, InspectorType::UInt8), QStringLiteral("254"));
        QCOMPARE(valueOf(bytes, InspectorType::Int16), QStringLiteral("-2"));      // 0xFFFE
        QCOMPARE(valueOf(bytes, InspectorType::UInt16), QStringLiteral("65534"));
        QCOMPARE(valueOf(bytes, InspectorType::Int16, ByteOrder::Big), QStringLiteral("-257")); // 0xFEFF
        QCOMPARE(valueOf(bytes, InspectorType::UInt16, ByteOrder::Big), QStringLiteral("65279"));
        QCOMPARE(valueOf(bytes, InspectorType::UInt32), QStringLiteral("65534"));
        QCOMPARE(valueOf(bytes, InspectorType::Int64), QStringLiteral("-1152921504606781442")); // 0xF00000000000FFFE
        QCOMPARE(valueOf(bytes, InspectorType::UInt64, ByteOrder::Big), QStringLiteral("18374405004694913264"));
        QCOMPARE(valueOf(QByteArray::fromHex("01"), InspectorType::Int16), QStringLiteral("(none)")); // too few bytes
    }

    void floatsAndCharacters()
    {
        QCOMPARE(valueOf(QByteArray::fromHex("0000803F"), InspectorType::Float32), QStringLiteral("1"));
        QCOMPARE(valueOf(QByteArray::fromHex("3FF0000000000000"), InspectorType::Float64, ByteOrder::Big), QStringLiteral("1"));
        QCOMPARE(valueOf(QByteArray::fromHex("0000C07F"), InspectorType::Float32), QStringLiteral("NaN"));
        QCOMPARE(valueOf(QByteArray::fromHex("A5"), InspectorType::Binary), QStringLiteral("10100101"));
        QCOMPARE(valueOf("A", InspectorType::Ascii), QStringLiteral("A"));
        QCOMPARE(valueOf(QByteArray::fromHex("00"), InspectorType::Ascii), QStringLiteral("—"));
        QCOMPARE(valueOf("\xC3\xA4", InspectorType::Utf8), QStringLiteral("ä (U+00E4)"));
        QCOMPARE(valueOf(QByteArray::fromHex("E400"), InspectorType::Utf16), QStringLiteral("ä (U+00E4)"));
        QCOMPARE(valueOf(QByteArray::fromHex("D83DDE00"), InspectorType::Utf16, ByteOrder::Big), QStringLiteral("😀 (U+1F600)"));
        QCOMPARE(valueOf(QByteArray::fromHex("C3"), InspectorType::Utf8), QStringLiteral("(none)")); // cut off
    }

    void datesAndGuids()
    {
        QCOMPARE(valueOf(QByteArray::fromHex("00F15365"), InspectorType::UnixTime32), QStringLiteral("2023-11-14 22:13:20 UTC"));
        QCOMPARE(valueOf(QByteArray::fromHex("00803ED5DEB19D01"), InspectorType::FileTime), QStringLiteral("1970-01-01 00:00:00 UTC"));
        // 2023-11-30 21:18:28 in FAT/ZIP form: time word, then date word.
        QCOMPARE(valueOf(QByteArray::fromHex("4EAA7E57"), InspectorType::DosDateTime), QStringLiteral("2023-11-30 21:18:28"));
        QCOMPARE(valueOf(QByteArray::fromHex("000102030405060708090A0B0C0D0E0F"), InspectorType::Guid),
                 QStringLiteral("{03020100-0504-0706-0809-0A0B0C0D0E0F}"));
    }

    void bytesAsText()
    {
        QCOMPARE(hexString(QByteArray::fromHex("4a50ff")), QStringLiteral("4A 50 FF"));
        QCOMPARE(hexString(QByteArray::fromHex("4a50ff"), false, QChar()), QStringLiteral("4a50ff"));
        QCOMPARE(cArray(QByteArray::fromHex("0102")), QStringLiteral("{\n    0x01, 0x02\n}"));
        QCOMPARE(*bytesFromHex(QStringLiteral("4A 50 ff")), QByteArray::fromHex("4A50FF"));
        QCOMPARE(*bytesFromHex(QStringLiteral("{ 0x4A, 0x50 }")), QByteArray::fromHex("4A50"));
        QVERIFY(!bytesFromHex(QStringLiteral("4G")));
        QVERIFY(!bytesFromHex(QStringLiteral("ABC")));
        QVERIFY(looksBinary(QByteArray("PNG\0\x01", 5)));
        QVERIFY(!looksBinary("plain text"));
    }

    void countingCharacters()
    {
        const QByteArray text = "aä😀" "z"; // a, a-umlaut, an emoji, z
        QCOMPARE(countCharacters(text, Encoding::Utf8), 4);
        QCOMPARE(countCharacters(text, Encoding::Windows1252), 8); // every byte is one
        Document document;
        document.insert(0, text);
        const PieceTable table = document.snapshot();
        QCOMPARE(countCharacters(table, Encoding::Utf8), 4);
        QCOMPARE(countCharacters(table, Encoding::Utf8, nullptr, 3), 2); // up to byte 3: "aä"
        QCOMPARE(offsetOfCharacter(table, Encoding::Utf8, 0), 0);
        QCOMPARE(offsetOfCharacter(table, Encoding::Utf8, 2), 3); // 😀 starts at byte 3
        QCOMPARE(offsetOfCharacter(table, Encoding::Utf8, 3), 7);
        QCOMPARE(offsetOfCharacter(table, Encoding::Utf8, 99), 8); // beyond the end: the end
        const std::atomic_bool cancelled = true;
        QCOMPARE(countCharacters(table, Encoding::Utf8, &cancelled), -1);
    }

    void offsetsTypedByTheUser()
    {
        QCOMPARE(parseOffset(QStringLiteral("0x1F"), 0), 31);
        QCOMPARE(parseOffset(QStringLiteral("1Fh"), 0), 31);
        QCOMPARE(parseOffset(QStringLiteral("$1f"), 0), 31);
        QCOMPARE(parseOffset(QStringLiteral("1F"), 0), 31); // only hex has letters
        QCOMPARE(parseOffset(QStringLiteral("31"), 0), 31);
        QCOMPARE(parseOffset(QStringLiteral("1_000"), 0), 1000);
        QCOMPARE(parseOffset(QStringLiteral("+16"), 10), 26);
        QCOMPARE(parseOffset(QStringLiteral("-0x10"), 32), 16);
        QVERIFY(!parseOffset(QStringLiteral("two"), 0));
        QVERIFY(!parseOffset(QString(), 0));
    }

    // The address calculator: virtual address ↔ file offset through the sections
    // of PE, ELF and Mach-O files.
    void executableAddresses()
    {
        const auto load = [](const char *name) {
            QFile file(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/binary-formats/") + QLatin1String(name));
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const auto mapOf = [](const QByteArray &bytes) {
            return readExecutableMap([&bytes](qint64 at, qint64 length) { return bytes.mid(at, length); }, bytes.size());
        };

        // PE32: image base 0x400000, .text at RVA 0x2000 from file offset 0x200 (0x200 bytes).
        QByteArray dll = load("Library.dll");
        QVERIFY(!dll.isEmpty());
        auto pe = mapOf(dll);
        QVERIFY(pe);
        QCOMPARE(pe->kind, ExecutableMap::Kind::Pe);
        QCOMPARE(pe->format, QStringLiteral("PE32"));
        QCOMPARE(pe->imageBase, 0x400000u);
        ExecutableMap::Place place = pe->locate(0x402010);
        QCOMPARE(place.fileOffset, std::optional<qint64>(0x210));
        QCOMPARE(place.region, QStringLiteral(".text"));
        QCOMPARE(pe->addressOf(0x210).address, std::optional<quint64>(0x402010));
        QCOMPARE(pe->addressOf(0x10).address, std::optional<quint64>(0x400010));
        QCOMPARE(pe->addressOf(0x10).region, QStringLiteral("headers"));
        QVERIFY(pe->locate(0x402200).region.isEmpty()); // behind .text
        QVERIFY(!pe->locate(0x402200).fileOffset);
        QVERIFY(!pe->addressOf(0x400).address); // the end of the file
        // A larger virtual size: the rest of .text is zero-filled, not in the file.
        const qsizetype text = dll.indexOf(QByteArray(".text\0\0\0", 8));
        QVERIFY(text > 0);
        qToLittleEndian<quint32>(0x400, dll.data() + text + 8);
        pe = mapOf(dll);
        place = pe->locate(0x402300);
        QCOMPARE(place.region, QStringLiteral(".text"));
        QVERIFY(!place.fileOffset);
        QCOMPARE(pe->locate(0x4021FF).fileOffset, std::optional<qint64>(0x3FF));

        // ELF64: one LOAD segment at 0x401000 from offset 0x78, section .text inside it.
        const auto elf = mapOf(load("hello.elf"));
        QVERIFY(elf);
        QCOMPARE(elf->format, QStringLiteral("ELF64"));
        QCOMPARE(elf->imageBase, 0x401000u);
        place = elf->locate(0x401004);
        QCOMPARE(place.fileOffset, std::optional<qint64>(0x7C));
        QCOMPARE(place.region, QStringLiteral(".text"));
        QCOMPARE(elf->addressOf(0x7C).address, std::optional<quint64>(0x401004));
        QVERIFY(!elf->addressOf(0).address); // the ELF header is not in a loaded segment here

        // Mach-O 64-bit: __TEXT at 0x100000000 from offset 0.
        const auto macho = mapOf(load("tool.macho"));
        QVERIFY(macho);
        QCOMPARE(macho->format, QStringLiteral("Mach-O 64-bit"));
        QCOMPARE(macho->imageBase, Q_UINT64_C(0x100000000));
        QCOMPARE(macho->addressOf(0x10).address, std::optional<quint64>(Q_UINT64_C(0x100000010)));
        QVERIFY(macho->addressOf(0x10).region.startsWith(QLatin1String("__TEXT")));
        QCOMPARE(macho->locate(Q_UINT64_C(0x100000010)).fileOffset, std::optional<qint64>(0x10));

        // Anything else, and damaged headers.
        QVERIFY(!mapOf(QByteArray(100, 'x')));
        QVERIFY(!mapOf(QByteArray("MZ") + QByteArray(100, '\xFF')));
        QVERIFY(!mapOf(dll.first(0x80)) || mapOf(dll.first(0x80))->regions.size() <= 1);

        QCOMPARE(parseAddress(QStringLiteral("0x401000")), std::optional<quint64>(0x401000));
        QCOMPARE(parseAddress(QStringLiteral("401000h")), std::optional<quint64>(0x401000));
        QCOMPARE(parseAddress(QStringLiteral("401000")), std::optional<quint64>(0x401000)); // hex without a prefix
        QCOMPARE(parseAddress(QStringLiteral("00000001`40001000")), std::optional<quint64>(Q_UINT64_C(0x140001000)));
        QCOMPARE(parseAddress(QStringLiteral("#16")), std::optional<quint64>(16));
        QVERIFY(!parseAddress(QStringLiteral("main")));
        QVERIFY(!parseAddress(QString()));
    }

    // View → Strings: ASCII and UTF-16 runs with a minimum length, at any alignment,
    // also across the scan's blocks.
    void stringsInBinaries()
    {
        const auto utf16 = [](const char *text) {
            QByteArray out;
            for (const char *p = text; *p; ++p)
                out += QByteArray(1, *p) + QByteArray(1, '\0');
            return out;
        };
        const auto scan = [](const QByteArray &bytes, StringScanOptions options = {}) {
            QList<FoundString> all;
            const bool done = scanStrings(PieceTable::fromBytes(bytes), options, nullptr,
                                          [&](QList<FoundString> &&batch) { all += batch; });
            std::sort(all.begin(), all.end(), [](const FoundString &a, const FoundString &b) { return a.offset < b.offset; });
            QStringList rows;
            for (const FoundString &s : all)
                rows << QStringLiteral("%1 %2 %3 %4").arg(s.offset).arg(s.length).arg(s.utf16 ? "U" : "A", s.text);
            return done ? rows : QStringList({"cancelled"});
        };
        // "d\0" after "Hello, world" is a UTF-16 "d" of one character: too short.
        QByteArray bytes = QByteArray("\x01\x02" "abc\0" "Hello, world\0\xFF", 20); // 0..19
        bytes += utf16("Wide string");                                            // 20..41
        bytes += QByteArray("\0\0x\ty z\x01", 9);                                  // "x\ty z" at 44
        bytes += QByteArray("\x7F\x7F", 2) + utf16("Odd") + utf16("!") + QByteArray("\xFF", 1); // UTF-16 at 53 (odd)
        QCOMPARE(scan(bytes), QStringList({"6 12 A Hello, world", "20 22 U Wide string", "44 5 A x\ty z", "53 8 U Odd!"}));
        StringScanOptions only;
        only.utf16 = false;
        only.minLength = 3;
        QCOMPARE(scan(bytes, only), QStringList({"2 3 A abc", "6 12 A Hello, world", "44 5 A x\ty z"}));
        only = {};
        only.ascii = false;
        QCOMPARE(scan(bytes, only), QStringList({"20 22 U Wide string", "53 8 U Odd!"}));

        // Across the 1 MB blocks; long strings cut in the list but with their whole length.
        QByteArray big(1024 * 1024 + 64, '\0');
        big.replace(1024 * 1024 - 5, 14, "BoundaryString");
        QByteArray wide = utf16("WideBoundary");
        big.replace(1024 * 1024 + 20, wide.size(), wide);
        QCOMPARE(scan(big), QStringList({"1048571 14 A BoundaryString", "1048596 24 U WideBoundary"}));
        StringScanOptions shortText;
        shortText.maxTextLength = 8;
        QCOMPARE(scan(big, shortText).first(), QStringLiteral("1048571 14 A Boundary") + QChar(0x2026));
        StringScanOptions few;
        few.maxResults = 1;
        QCOMPARE(scan(bytes, few).size(), 1);

        const std::atomic_bool cancelled = true;
        QVERIFY(!scanStrings(PieceTable::fromBytes(bytes), {}, &cancelled, [](QList<FoundString> &&) {}));
    }

    // The entropy bar: bits per byte, per block, sampled in large blocks.
    void entropy()
    {
        QCOMPARE(shannonEntropy({}), 0.0);
        QCOMPARE(shannonEntropy("AAAA"), 0.0);
        QCOMPARE(shannonEntropy("ABABABAB"), 1.0);
        QByteArray all;
        for (int i = 0; i < 256; ++i)
            all += char(i);
        QCOMPARE(shannonEntropy(all), 8.0);

        quint32 seed = 12345;
        const auto random = [&seed](qint64 n) {
            QByteArray out(n, Qt::Uninitialized);
            for (char &c : out) {
                seed = seed * 1103515245u + 12345u;
                c = char(seed >> 24);
            }
            return out;
        };
        QByteArray mixed = QByteArray(4096, '\0') + random(4096);
        EntropyProfile profile = entropyProfile(PieceTable::fromBytes(mixed), 8);
        QCOMPARE(profile.blockSize, 1024);
        QCOMPARE(profile.values.size(), size_t(8));
        for (int i = 0; i < 4; ++i)
            QCOMPARE(profile.values[size_t(i)], 0.0f);
        for (int i = 4; i < 8; ++i)
            QVERIFY2(profile.values[size_t(i)] > 7.7f, qPrintable(QString::number(profile.values[size_t(i)])));
        // Small files get fewer blocks of at least 1 KB.
        QCOMPARE(entropyProfile(PieceTable::fromBytes(QByteArray(3000, 'x')), 1024).values.size(), size_t(3));
        QVERIFY(entropyProfile(PieceTable(), 1024).values.empty());

        // Large blocks are sampled: 8 MB in 4 blocks of 2 MB, the third random.
        QByteArray big = QByteArray(4 * 1024 * 1024, 'a') + random(2 * 1024 * 1024) + QByteArray(2 * 1024 * 1024, 'b');
        profile = entropyProfile(PieceTable::fromBytes(big), 4);
        QCOMPARE(profile.values.size(), size_t(4));
        QCOMPARE(profile.values[0], 0.0f);
        QVERIFY(profile.values[2] > 7.9f);
        QCOMPARE(profile.values[3], 0.0f);

        const std::atomic_bool cancelled = true;
        QVERIFY(entropyProfile(PieceTable::fromBytes(big), 4, &cancelled).values.empty());
    }

    // names from IDA/Ghidra/linker exports.
    void symbolFiles()
    {
        QFile program(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/hashes/imports32.exe")); // .idata at 0x401000
        QVERIFY(program.open(QIODevice::ReadOnly));
        const QByteArray bytes = program.readAll();
        const auto map = readExecutableMap([&](qint64 at, qint64 length) { return bytes.mid(at, length); }, bytes.size());
        QVERIFY(map);

        // IDA .map: section:offset, resolved through the section's name.
        const QByteArray idaMap = "\r\n Start         Length     Name                   Class\r\n"
                                  " 0001:00000000 000001F4H .idata                  DATA\r\n\r\n"
                                  "  Address         Publics by Value\r\n\r\n"
                                  " 0001:00000010       g_config\r\n"
                                  " 0001:00000000       ImportTable\r\n\r\n"
                                  "Program entry point at 0001:00000000\r\n";
        auto file = readSymbolFile(idaMap, &*map);
        QVERIFY(file);
        QCOMPARE(file->format, QStringLiteral("map"));
        QCOMPARE(file->symbols.size(), size_t(2));
        QCOMPARE(file->symbols[0].name, QStringLiteral("ImportTable")); // sorted by address
        QCOMPARE(file->symbols[0].address, quint64(0x401000));
        QCOMPARE(file->symbols[1].address, quint64(0x401010));
        QVERIFY(!readSymbolFile(idaMap, nullptr)); // without the program nothing resolves
        // The Microsoft linker's .map has the address itself ("Rva+Base").
        const QByteArray msvcMap = "  Address         Publics by Value              Rva+Base               Lib:Object\n\n"
                                   " 0001:00000020       _main                      00401020 f   main.obj\n"
                                   " 0002:00000000       ??_C@_05@hello             00402000     main.obj\n";
        file = readSymbolFile(msvcMap, nullptr);
        QCOMPARE(file->symbols.size(), size_t(2));
        QCOMPARE(file->symbols[0].name, QStringLiteral("_main"));
        QCOMPARE(file->symbols[1].address, quint64(0x402000));

        // IDA .lst: procedures, labels and named data.
        const QByteArray lst = ".text:00401040 ; =============== S U B R O U T I N E ===\n"
                               ".text:00401040 sub_401040      proc near\n"
                               ".text:00401045 loc_401045:\n"
                               ".text:00401046                 retn\n"
                               ".data:00403000 aKernel32Dll    db 'KERNEL32.dll',0\n";
        file = readSymbolFile(lst, nullptr);
        QCOMPARE(file->format, QStringLiteral("lst"));
        QCOMPARE(file->symbols.size(), size_t(3));
        QCOMPARE(file->symbols[1].name, QStringLiteral("loc_401045"));
        QCOMPARE(file->symbols[2].name, QStringLiteral("aKernel32Dll"));

        // Ghidra's symbol table as CSV ("ram:" and external entries).
        const QByteArray csv = "\"Name\",\"Location\",\"Type\",\"Namespace\"\n"
                               "\"FUN_00401050\",\"00401050\",\"Function\",\"Global\"\n"
                               "\"s_Hello_00403010\",\"ram:00403010\",\"Data Label\",\"Global\"\n"
                               "\"CreateFileW\",\"External[00000000]\",\"Function\",\"KERNEL32.DLL\"\n";
        file = readSymbolFile(csv, nullptr);
        QCOMPARE(file->format, QStringLiteral("csv"));
        QCOMPARE(file->symbols.size(), size_t(2));
        QCOMPARE(file->symbols[1].address, quint64(0x403010));

        // Plain lists: nm ("address type name") and "name address".
        file = readSymbolFile("0000000000401060 T main\n0000000000401070 t helper\nstart 0x401000\n# comment\n", nullptr);
        QCOMPARE(file->format, QStringLiteral("list"));
        QCOMPARE(file->symbols.size(), size_t(3));
        QCOMPARE(file->symbols[0].name, QStringLiteral("start"));
        QCOMPARE(file->symbols[2].name, QStringLiteral("helper"));
        QVERIFY(!readSymbolFile("just some text\nwith words\n", nullptr));
    }

    // changed bytes against the original, IDA .dif and IPS.
    void bytePatches()
    {
        const auto reader = [](const QByteArray &data) {
            return [data](qint64 offset, qint64 length) { return data.mid(offset, length); };
        };
        const std::atomic_bool running = false;
        const QByteArray original = "ABCDEFGH";
        const QByteArray patched = "AXCDYZGHIJ";
        auto list = comparePatches(reader(original), original.size(), reader(patched), patched.size(), running);
        QVERIFY(list);
        QCOMPARE(list->patches.size(), size_t(3));
        QCOMPARE(list->patches[0].offset, 1);
        QCOMPARE(list->patches[0].original, QByteArray("B"));
        QCOMPARE(list->patches[0].patched, QByteArray("X"));
        QCOMPARE(list->patches[1].offset, 4);
        QCOMPARE(list->patches[1].original, QByteArray("EF"));
        QCOMPARE(list->patches[1].patched, QByteArray("YZ"));
        QCOMPARE(list->patches[2].offset, 8); // added at the end
        QVERIFY(list->patches[2].original.isEmpty());
        QCOMPARE(list->patches[2].patched, QByteArray("IJ"));
        QVERIFY(list->complete);
        // Only the given ranges (what a document edited).
        const std::vector<std::pair<qint64, qint64>> ranges{{3, 6}};
        auto part = comparePatches(reader(original), original.size(), reader(patched), patched.size(), running, &ranges);
        QCOMPARE(part->patches.size(), size_t(2)); // [4, 6) and the end
        QCOMPARE(part->patches[0].offset, 4);
        // A limit.
        auto limited = comparePatches(reader(original), original.size(), reader(patched), patched.size(), running, nullptr, 2);
        QVERIFY(!limited->complete);
        // Across block boundaries (1 MB): one run.
        QByteArray big(3 * 1024 * 1024, 'a');
        QByteArray changed = big;
        changed.replace(1024 * 1024 - 2, 4, "WXYZ");
        auto across = comparePatches(reader(big), big.size(), reader(changed), changed.size(), running);
        QCOMPARE(across->patches.size(), size_t(1));
        QCOMPARE(across->patches[0].patched, QByteArray("WXYZ"));
        const std::atomic_bool stop = true;
        QVERIFY(!comparePatches(reader(big), big.size(), reader(changed), changed.size(), stop));

        // IDA .dif: one line per byte inside the original.
        const QByteArray dif = writeIdaDif(*list, "game.exe", 0x10);
        QCOMPARE(dif, QByteArray("This difference file was created by IDA\r\n\r\ngame.exe\r\n"
                                 "00000011: 42 58\r\n00000014: 45 59\r\n00000015: 46 5A\r\n"));
        QString error;
        auto imported = readIdaDif(dif, &error);
        QVERIFY2(imported, qPrintable(error));
        QCOMPARE(imported->patches.size(), size_t(2)); // neighbours joined
        QCOMPARE(imported->patches[1].offset, 0x14);
        QCOMPARE(imported->patches[1].original, QByteArray("EF"));
        QCOMPARE(imported->patches[1].patched, QByteArray("YZ"));
        QVERIFY(!imported->truncateTo);
        QVERIFY(readIdaDif("0000000A: 00 90\nnext line is wrong\n", &error) == std::nullopt);
        QVERIFY(error.contains("2"));
        QVERIFY(!readIdaDif("only a header\n", &error));
        QVERIFY(readIdaDif("x\n\n0000000000401000:74 EB\n", &error)); // 64-bit offsets, no space

        // IPS: records with 24-bit offsets; the growth as a record; shrinking as truncation.
        auto ips = writeIps(*list, &error);
        QVERIFY(ips);
        QCOMPARE(*ips, QByteArray("PATCH"
                                  "\x00\x00\x01\x00\x01X"
                                  "\x00\x00\x04\x00\x02YZ"
                                  "\x00\x00\x08\x00\x02IJ"
                                  "EOF",
                                  5 + 6 + 7 + 7 + 3));
        auto back = readIps(*ips, &error);
        QVERIFY2(back, qPrintable(error));
        QCOMPARE(back->patches.size(), size_t(3));
        QCOMPARE(back->patches[2].offset, 8);
        QCOMPARE(back->patches[2].patched, QByteArray("IJ"));
        auto shorter = comparePatches(reader(original), original.size(), reader("ABC"), 3, running);
        auto truncating = writeIps(*shorter, &error);
        QVERIFY(truncating->endsWith(QByteArray("EOF\x00\x00\x03", 6)));
        QCOMPARE(readIps(*truncating, &error)->truncateTo, std::optional<qint64>(3));
        // A run record (size 0): 5 times 'Q' at 0x10.
        auto run = readIps(QByteArray("PATCH\x00\x00\x10\x00\x00\x00\x05QEOF", 16), &error);
        QVERIFY(run);
        QCOMPARE(run->patches[0].patched, QByteArray("QQQQQ"));
        QVERIFY(!readIps(QByteArray("PATCH\x00\x00\x10\x00\x05" "ab", 12), &error)); // cut off
        QVERIFY(!readIps("NOPATCH", &error));
        PatchList far;
        far.patches.push_back({0x1000000, "a", "b"});
        QVERIFY(!writeIps(far, &error));
        QVERIFY(error.contains("16 MB"));
        PatchList eof;
        eof.patches.push_back({0x454F46, "a", "b"});
        QVERIFY(!writeIps(eof, &error));
        // Longer than one record: split in pieces of 65535.
        PatchList longer;
        longer.patches.push_back({0, QByteArray(70000, 'a'), QByteArray(70000, 'b')});
        auto split = readIps(*writeIps(longer, &error), &error);
        QCOMPARE(split->patches.size(), size_t(2));
        QCOMPARE(split->patches[1].offset, 65535);
    }
};

QTEST_MAIN(TestBytes)
#include "tst_bytes.moc"
