// Byte operations, finding values and XPath/JSONPath over binary parts.

#include "core/BinaryTemplate.h"
#include "core/BinaryText.h"
#include "core/ByteOps.h"
#include "core/Calculator.h"
#include "core/Entropy.h"
#include "core/PieceTable.h"
#include "core/ValueSearch.h"
#include "editor/BinaryQuery.h"

#include <QFile>
#include <QtTest>

using namespace wplus;

namespace {

QByteArray hex(const char *text)
{
    return QByteArray::fromHex(text);
}

QByteArray run(const QByteArray &bytes, ByteOps::Op op, quint64 operand = 0, int unit = 1, bool bigEndian = false,
               bool isSigned = false)
{
    ByteOps::Options options;
    options.op = op;
    options.operand = operand;
    options.unit = unit;
    options.bigEndian = bigEndian;
    options.isSigned = isSigned;
    return ByteOps::apply(bytes, options).value_or(QByteArray("ERROR"));
}

std::vector<qint64> offsets(const ValueSearch::Result &result)
{
    std::vector<qint64> out;
    for (const ValueSearch::Hit &hit : result.hits)
        out.push_back(hit.offset);
    return out;
}

ValueSearch::Result search(const QByteArray &data, const QString &text, ValueSearch::Kind kind, int size, bool bigEndian = false,
                           bool aligned = false)
{
    ValueSearch::Query query;
    query.kind = kind;
    query.size = size;
    query.bigEndian = bigEndian;
    query.aligned = aligned;
    QString error;
    const auto parsed = ValueSearch::parse(text, query, &error);
    if (!parsed)
        qFatal("%s", qPrintable(error));
    std::atomic_bool cancelled = false;
    return ValueSearch::find([&data](qint64 offset, qint64 length) { return data.mid(offset, length); }, 0, data.size(), *parsed,
                             cancelled);
}

// A template's nodes as the binary analysis lists them.
BinaryStructure structureOf(const TemplateResult &result)
{
    BinaryStructure structure;
    for (const TemplateNode &node : result.nodes) {
        BinaryRegion region;
        region.start = node.start;
        region.end = node.end;
        region.name = node.name;
        region.field = node.field;
        region.type = node.field ? node.type : node.typeName;
        region.value = node.value;
        region.parent = node.parent;
        structure.regions.push_back(region);
    }
    return structure;
}

} // namespace

class TestByteOps : public QObject
{
    Q_OBJECT

private slots:
    void arithmeticAndBits()
    {
        using Op = ByteOps::Op;
        QCOMPARE(run(hex("0102FF"), Op::Add, 1), hex("020300"));
        QCOMPARE(run(hex("0102FF"), Op::Xor, 0xFF), hex("FEFD00"));
        QCOMPARE(run(hex("0102"), Op::Not), hex("FEFD"));
        QCOMPARE(run(hex("0102"), Op::Negate), hex("FFFE"));
        QCOMPARE(run(hex("0180"), Op::ShiftLeft, 1), hex("0200"));
        QCOMPARE(run(hex("80"), Op::ShiftRight, 1, 1, false, true), hex("C0")); // arithmetic
        QCOMPARE(run(hex("80"), Op::ShiftRight, 1), hex("40"));
        QCOMPARE(run(hex("81"), Op::RotateLeft, 1), hex("03"));
        QCOMPARE(run(hex("81"), Op::RotateRight, 9), hex("C0")); // 9 % 8
        // 16-bit units in both orders; a trailing odd byte stays.
        QCOMPARE(run(hex("FF0001"), Op::Add, 1, 2), hex("000101"));       // LE: 0x00FF + 1 = 0x0100
        QCOMPARE(run(hex("00FF01"), Op::Add, 1, 2, true), hex("010001")); // BE
        QCOMPARE(run(hex("0A00F6FF"), Op::Divide, 0xFFFE, 2, false, true), hex("FBFF0500")); // 10 / -2, -10 / -2
        QCOMPARE(run(hex("11223344"), Op::SwapOrder, 0, 4), hex("44332211"));
        QCOMPARE(run(hex("112233"), Op::Reverse), hex("332211"));
        QCOMPARE(run(hex("0102030405060708"), Op::Set, 0x1122, 4, true), hex("0000112200001122"));
        QCOMPARE(run(hex("0102030405"), Op::Multiply, 3, 8), hex("0102030405")); // no whole unit
        ByteOps::Options fill;
        fill.op = Op::Fill;
        fill.pattern = hex("ABCD");
        QCOMPARE(*ByteOps::apply(QByteArray(5, 0), fill), hex("ABCDABCDAB"));
        QString error;
        ByteOps::Options divide;
        divide.op = Op::Divide;
        QVERIFY(!ByteOps::apply(hex("01"), divide, &error));
        QVERIFY(!error.isEmpty());
    }

    void operandsAndPatterns()
    {
        QCOMPARE(ByteOps::parseOperand("255", 1), quint64(255));
        QVERIFY(!ByteOps::parseOperand("256", 1));
        QCOMPARE(ByteOps::parseOperand("-1", 2), quint64(0xFFFF));
        QCOMPARE(ByteOps::parseOperand("0x1F", 1), quint64(31));
        QCOMPARE(ByteOps::parseOperand("0b101", 1), quint64(5));
        QCOMPARE(ByteOps::parseOperand("10h", 2), quint64(16));
        QVERIFY(!ByteOps::parseOperand("x", 4));
        QCOMPARE(*ByteOps::parseHexPattern("DE AD be ef"), hex("DEADBEEF"));
        QVERIFY(!ByteOps::parseHexPattern("ABC"));
        QVERIFY(!ByteOps::parseHexPattern("ZZ"));
    }

    void findingIntegers()
    {
        QByteArray data(64, 0);
        data.replace(3, 4, hex("2A000000"));  // 42 LE at 3 (unaligned)
        data.replace(20, 4, hex("0000002A")); // 42 BE at 20 (and LE at 23: a lone 2A between zeros)
        data.replace(32, 2, hex("FEFF"));     // -2 as Int16 LE
        using K = ValueSearch::Kind;
        QCOMPARE(offsets(search(data, "42", K::Unsigned, 4)), std::vector<qint64>({3, 23}));
        QCOMPARE(offsets(search(data, "42", K::Unsigned, 4, false, true)), std::vector<qint64>());
        QCOMPARE(offsets(search(data, "0x2A", K::Unsigned, 4, true)), std::vector<qint64>({0, 20}));
        QCOMPARE(offsets(search(data, "0x2A", K::Unsigned, 4, true, true)), std::vector<qint64>({0, 20}));
        QCOMPARE(offsets(search(data, "-2", K::Signed, 2)), std::vector<qint64>({32}));
        QCOMPARE(search(data, "-2", K::Signed, 2).hits.front().value, QStringLiteral("-2"));
        // A range is read at every offset.
        const auto range = search(data, "40..50", K::Unsigned, 1);
        QCOMPARE(offsets(range), std::vector<qint64>({3, 23}));
        QCOMPARE(offsets(search(data, "> 250", K::Unsigned, 1)), std::vector<qint64>({32, 33}));
        QString error;
        ValueSearch::Query byte;
        byte.size = 1;
        byte.kind = K::Signed;
        QVERIFY(!ValueSearch::parse("200", byte, &error));
        QVERIFY(!ValueSearch::parse("5..1", byte, &error));
        QVERIFY(!ValueSearch::parse("", byte, &error));
    }

    void findingFloats()
    {
        QByteArray data(40, 0);
        const float f = 3.14159f;
        data.replace(5, 4, QByteArray(reinterpret_cast<const char *>(&f), 4)); // LE on x86 / ARM
        const double d = -1.5;
        data.replace(16, 8, QByteArray(reinterpret_cast<const char *>(&d), 8));
        using K = ValueSearch::Kind;
        QCOMPARE(offsets(search(data, "3.14159", K::Float, 4)), std::vector<qint64>({5}));
        QCOMPARE(offsets(search(data, "3.14 +- 0.01", K::Float, 4)), std::vector<qint64>({5}));
        QCOMPARE(offsets(search(data, "3.2", K::Float, 4)), std::vector<qint64>());
        QCOMPARE(offsets(search(data, "-1.5", K::Float, 8)), std::vector<qint64>({16}));
    }

    // Values across the 1 MiB pieces are found once; many hits stop at the limit.
    void largeDataAndLimits()
    {
        QByteArray data((1 << 20) * 2 + 10, 0);
        const qint64 border = (1 << 20) - 2;
        data.replace(border, 4, hex("EFBEADDE"));
        ValueSearch::Query query;
        query.kind = ValueSearch::Kind::Unsigned;
        query.size = 4;
        const auto parsed = ValueSearch::parse("0xDEADBEEF", query);
        std::atomic_bool cancelled = false;
        const auto read = [&data](qint64 offset, qint64 length) { return data.mid(offset, length); };
        QCOMPARE(offsets(ValueSearch::find(read, 0, data.size(), *parsed, cancelled)), std::vector<qint64>({border}));
        const auto zeros = ValueSearch::parse("0", query);
        const ValueSearch::Result many = ValueSearch::find(read, 0, data.size(), *zeros, cancelled, 100);
        QCOMPARE(many.hits.size(), size_t(100));
        QVERIFY(many.truncated);
        cancelled = true;
        QVERIFY(ValueSearch::find(read, 0, data.size(), *zeros, cancelled).cancelled);
    }

    // Intel HEX, S-Records and Base64, checked against published examples.
    void intelHex()
    {
        using namespace BinaryText;
        const QByteArray text = ":10010000214601360121470136007EFE09D2190140\n:00000001FF\n";
        QCOMPARE(detect(text), Kind::IntelHex);
        Decoded decoded = decode(Kind::IntelHex, text);
        QVERIFY2(decoded.error.isEmpty(), qPrintable(decoded.error));
        QCOMPARE(decoded.address, quint64(0x100));
        QCOMPARE(decoded.bytes, hex("214601360121470136007EFE09D21901"));
        QCOMPARE(encode(Kind::IntelHex, decoded.bytes, {.address = 0x100}), text);
        // Extended linear addresses, a record split at the 64 KB page, a start address, a gap.
        EncodeOptions options;
        options.address = 0x1FFF8;
        options.start = 0x12345678;
        const QByteArray bytes = QByteArray("ABCDEFGHIJKLMNOPQRST");
        const QByteArray written = encode(Kind::IntelHex, bytes, options);
        QVERIFY(written.startsWith(":020000040001F9\n:08FFF800"));
        QVERIFY(written.contains(":020000040002F8\n:0C000000"));
        QVERIFY(written.endsWith(":0400000512345678E3\n:00000001FF\n"));
        decoded = decode(Kind::IntelHex, written);
        QCOMPARE(decoded.address, quint64(0x1FFF8));
        QCOMPARE(decoded.bytes, bytes);
        QCOMPARE(decoded.start, quint64(0x12345678));
        decoded = decode(Kind::IntelHex, ":0100000041BE\n:0100040042B9\n:00000001FF\n", '\0');
        QCOMPARE(decoded.bytes, QByteArray("A\0\0\0B", 5));
        QCOMPARE(decoded.gapBytes, 3);
        // Errors name the line.
        decoded = decode(Kind::IntelHex, ":0100000041BE\n\n:0100000041BF\n");
        QCOMPARE(decoded.errorLine, 3);
        QVERIFY(!decoded.error.isEmpty());
        QCOMPARE(decode(Kind::IntelHex, "hello").errorLine, 1);
    }

    void sRecords()
    {
        using namespace BinaryText;
        const QByteArray text = "S00F000068656C6C6F202020202000003C\n"
                                "S11F00007C0802A6900100049421FFF07C6C1B787C8C23783C6000003863000026\n"
                                "S11F001C4BFFFFE5398000007D83637880010014382100107C0803A64E800020E9\n"
                                "S111003848656C6C6F20776F726C642E0A0042\n"
                                "S5030003F9\n"
                                "S9030000FC\n";
        QCOMPARE(detect(text), Kind::SRecord);
        const Decoded decoded = decode(Kind::SRecord, text);
        QVERIFY2(decoded.error.isEmpty(), qPrintable(decoded.error));
        QCOMPARE(decoded.records, 3);
        QCOMPARE(decoded.bytes.size(), 0x38 + 14);
        QVERIFY(decoded.bytes.endsWith(QByteArray("Hello world.\n\0", 14)));
        QCOMPARE(decoded.header, QByteArray("hello     \0\0", 12));
        EncodeOptions options;
        options.bytesPerRecord = 28;
        options.header = decoded.header;
        QCOMPARE(encode(Kind::SRecord, decoded.bytes, options), text);
        // Larger addresses use S2/S3 with S8/S7.
        options = {};
        options.address = 0x123456;
        QVERIFY(encode(Kind::SRecord, "AB", options).contains("S2061234564142"));
        QVERIFY(encode(Kind::SRecord, "AB", options).endsWith("S804000000FB\n"));
        options.address = 0x12345678;
        const QByteArray s3 = encode(Kind::SRecord, "AB", options);
        QVERIFY(s3.contains("\nS307123456784142"));
        QCOMPARE(decode(Kind::SRecord, s3).address, quint64(0x12345678));
        options.addressBytes = 2;
        QString error;
        QVERIFY(encode(Kind::SRecord, "AB", options, &error).isEmpty());
        QVERIFY(!error.isEmpty());
        QCOMPARE(decode(Kind::SRecord, "S1130000285F245F2212226A000424290008237C2B\n").error.isEmpty(), false);
    }

    void base64()
    {
        using namespace BinaryText;
        QByteArray bytes(100, '\0');
        for (int i = 0; i < bytes.size(); ++i)
            bytes[i] = char(i * 7);
        const QByteArray text = encode(Kind::Base64, bytes);
        QCOMPARE(text.count('\n'), 2); // 136 characters in lines of 76
        QCOMPARE(detect(text), Kind::Base64);
        QCOMPARE(decode(Kind::Base64, text).bytes, bytes);
        const QByteArray pem = "-----BEGIN CERTIFICATE-----\r\nSGVs\r\nbG8=\r\n-----END CERTIFICATE-----\r\n";
        QCOMPARE(detect(pem), Kind::Base64);
        QCOMPARE(decode(Kind::Base64, pem).bytes, QByteArray("Hello"));
        QCOMPARE(decode(Kind::Base64, "-_8").bytes, hex("FBFF")); // Base64url
        QVERIFY(!decode(Kind::Base64, "not base64!").error.isEmpty());
        QCOMPARE(detect("Just some words."), std::nullopt);
    }

    // The programmer's calculator.
    void calculator()
    {
        using namespace Calculator;
        const auto value = [](const QString &text, const Context &context = {}) {
            const Result result = evaluate(text, context);
            return result.error.isEmpty() ? plainText(result.value) : QStringLiteral("ERROR ") + result.error;
        };
        QCOMPARE(value("0x1F40 + 3*512"), QStringLiteral("9536"));
        QCOMPARE(value("1F40h"), QStringLiteral("8000"));
        QCOMPARE(value("(0xABCD >> 4) & 0xF"), QStringLiteral("12"));
        QCOMPARE(value("(uchar)-1"), QStringLiteral("255"));
        QCOMPARE(value("7 / 2"), QStringLiteral("3"));
        QCOMPARE(value("7 / 2.0"), QStringLiteral("3.5"));
        QCOMPARE(value("1 << 40"), QStringLiteral("1099511627776"));
        QCOMPARE(value("0b1010 | 0x10"), QStringLiteral("26"));
        QVERIFY(value("1 +").startsWith(QLatin1String("ERROR")));
        QVERIFY(value("").startsWith(QLatin1String("ERROR")));
        QVERIFY(value("while (1) {}").startsWith(QLatin1String("ERROR"))); // the step limit
        // Variables and assignments.
        Context context;
        context.variables.insert(QStringLiteral("ans"), evaluate("41").value);
        context.variables.insert(QStringLiteral("half"), evaluate("0.5").value);
        QCOMPARE(value("ans + 1", context), QStringLiteral("42"));
        QCOMPARE(value("half * 3", context), QStringLiteral("1.5"));
        const Result assigned = evaluate("x = ans * 2", context);
        QCOMPARE(assigned.assignedTo, QStringLiteral("x"));
        QCOMPARE(plainText(assigned.value), QStringLiteral("82"));
        QVERIFY(evaluate("x == 82", context).error.contains(QLatin1String("x"))); // not kept by evaluate itself
        // Functions read the file.
        const QByteArray file = hex("0000000034120000");
        context.size = file.size();
        context.read = [&file](qint64 offset, qint64 length) { return file.mid(offset, length); };
        QCOMPARE(value("ReadUShort(4)", context), QStringLiteral("4660"));
        QCOMPARE(value("FileSize()", context), QStringLiteral("8"));
        // Formatting.
        QCOMPARE(toText(0xFF, 10, 8, true), QStringLiteral("-1"));
        QCOMPARE(toText(0xFF, 10, 16, true), QStringLiteral("255"));
        QCOMPARE(toText(0x1F4, 2, 16), QStringLiteral("0001 1111 0100"));
        QCOMPARE(toText(0x1234, 16, 8), QStringLiteral("34"));
        QCOMPARE(toText(~quint64(0), 10, 64, true), QStringLiteral("-1"));
        QCOMPARE(truncated(evaluate("-1").value, 16), quint64(0xFFFF));
        QCOMPARE(truncated(evaluate("3.9").value, 32), quint64(3));
        QCOMPARE(characters(0x41424300, 32), QStringLiteral("ABC."));
        QCOMPARE(bytes(0x1234, 16, false), hex("3412"));
        QCOMPARE(bytes(0x1234, 32, true), hex("00001234"));
        QCOMPARE(plainText(evaluate("255").value, true), QStringLiteral("0xFF"));
    }

    // View > Histogram: counts, entropy, finding a byte.
    void histogram()
    {
        QByteArray data((1 << 20) * 2 + 5, 'A');
        data[3] = '\0';
        data[(1 << 20) + 7] = char(0xFF);
        data[data.size() - 1] = char(0xFF);
        const PieceTable text = PieceTable::fromBytes(data);
        const ByteHistogram all = byteHistogram(text, 0, text.size());
        QCOMPARE(all.total, qint64(data.size()));
        QCOMPARE(all.counts[0], 1);
        QCOMPARE(all.counts[0xFF], 2);
        QCOMPARE(all.counts['A'], data.size() - 3);
        QCOMPARE(all.distinct(), 3);
        QVERIFY(all.entropy() > 0 && all.entropy() < 0.01);
        const ByteHistogram part = byteHistogram(text, 2, 4);
        QCOMPARE(part.total, 2);
        QCOMPARE(part.counts[0], 1);
        QCOMPARE(byteHistogram(PieceTable::fromBytes(QByteArray("\x01\x02", 2)), 0, 2).entropy(), 1.0);
        QCOMPARE(findByte(text, 0xFF, 0, text.size()), qint64((1 << 20) + 7));
        QCOMPARE(findByte(text, 0xFF, (1 << 20) + 8, text.size()), qint64(data.size() - 1));
        QCOMPARE(findByte(text, 0x42, 0, text.size()), -1);
        std::atomic_bool cancelled = true;
        QVERIFY(byteHistogram(text, 0, text.size(), &cancelled).cancelled);
    }

    // XPath/JSONPath on a template's parts: the ZIP template over a real archive.
    void pathsOverBinaryParts()
    {
        const QString dir = QStringLiteral(WPLUS_TEST_ASSETS_DIR);
        QFile templateFile(dir + QStringLiteral("/templates/ZIP.bt"));
        QVERIFY(templateFile.open(QIODevice::ReadOnly));
        QFile file(dir + QStringLiteral("/archives/mixed.zip"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        const auto program = BinaryTemplate::parse(QString::fromUtf8(templateFile.readAll()), QStringLiteral("ZIP.bt"));
        QVERIFY(program);
        std::atomic_bool cancelled = false;
        const TemplateResult result =
            program->run(bytes.size(), [&bytes](qint64 offset, qint64 length) { return bytes.mid(offset, length); }, cancelled);
        QVERIFY(result.error.isEmpty());
        const BinaryStructure structure = structureOf(result);
        const auto query = [&structure](const QString &path) {
            QString error;
            const auto parsed = ValuePath::parse(path, &error);
            if (!parsed)
                qFatal("%s: %s", qPrintable(path), qPrintable(error));
            QStringList values;
            for (const BinaryQuery::Match &match : BinaryQuery::run(structure, *parsed))
                values << BinaryQuery::valueOf(structure.regions[size_t(match.region)]).text;
            return values;
        };
        // All local file names; "file" answers for file[0], file[1], ...
        QCOMPARE(query("//file/name").size(), 5);
        QCOMPARE(query("//file/name").front(), QStringLiteral("readme.txt"));
        // Enums by name, numbers as numbers (also "42 (0x2A)"), attributes.
        QCOMPARE(query("//file[method='DEFLATED']/name"), QStringList({"docs/manual.txt", "src/main/app.c", "Größe ä.txt"}));
        QCOMPARE(query("//file[method=8]/name").size(), 0); // an enum compares by its name
        QCOMPARE(query("//file[compressedSize > 100]/name"), QStringList({"docs/manual.txt"}));
        QCOMPARE(query("/file[2]/name"), QStringList({"docs/"}));
        QCOMPARE(query("//entry[@offset > 1000]/name").size(), 5);
        QCOMPARE(query("$..end.entries"), QStringList({"5"}));
        const auto parsed = ValuePath::parse(QStringLiteral("//file[1]/name"));
        const auto matches = BinaryQuery::run(structure, *parsed);
        QCOMPARE(matches.size(), size_t(1));
        QCOMPARE(BinaryQuery::pathOf(structure, matches.front().region), QStringLiteral("/file[0]/name"));
        QCOMPARE(matches.front().start, 30);
    }
};

QTEST_GUILESS_MAIN(TestByteOps)
#include "tst_byteops.moc"
