// Binary templates: C declarations and 010 Editor templates run over a file.

#include "core/BinaryTemplate.h"

#include <QtTest>
#include <QtEndian>

using namespace wplus;

namespace {

struct Run
{
    std::shared_ptr<const BinaryTemplate> program;
    BinaryTemplate::ParseError parseError;
    TemplateResult result;
};

Run runTemplate(const QString &source, const QByteArray &file, TemplateRunOptions options = {},
                const BinaryTemplate::IncludeReader &include = {})
{
    Run run;
    run.program = BinaryTemplate::parse(source, QStringLiteral("test.bt"), include, &run.parseError);
    if (!run.program)
        return run;
    std::atomic_bool cancelled = false;
    run.result = run.program->run(
        file.size(), [&](qint64 offset, qint64 length) { return file.mid(offset, length); }, cancelled, options);
    return run;
}

// The node with this path ("header.size", "chunk[1].type"); nullptr if there is none.
const TemplateNode *node(const TemplateResult &result, const QString &path)
{
    const QStringList parts = path.split(QLatin1Char('.'));
    int parent = -1;
    const TemplateNode *found = nullptr;
    for (const QString &part : parts) {
        found = nullptr;
        for (size_t k = 0; k < result.nodes.size(); ++k) {
            if (result.nodes[k].parent == parent && result.nodes[k].name == part) {
                found = &result.nodes[k];
                parent = int(k);
                break;
            }
        }
        if (!found)
            return nullptr;
    }
    return found;
}

QByteArray le32(quint32 v)
{
    QByteArray b(4, '\0');
    qToLittleEndian(v, b.data());
    return b;
}

QByteArray le16(quint16 v)
{
    QByteArray b(2, '\0');
    qToLittleEndian(v, b.data());
    return b;
}

QByteArray be32(quint32 v)
{
    QByteArray b(4, '\0');
    qToBigEndian(v, b.data());
    return b;
}

} // namespace

class TestBinaryTemplate : public QObject
{
    Q_OBJECT

private slots:
    void cHeaderStructsAreReadInOrder()
    {
        const QString source = QStringLiteral(R"(
            // a C header pasted as it is
            typedef unsigned int DWORD_T;
            struct Header {
                char magic[4];
                unsigned short version;
                short delta;
                DWORD_T count;
                float scale;
            };
            struct Header header;
        )");
        QByteArray file = "WPLS" + le16(3) + le16(quint16(-2)) + le32(42);
        float scale = 1.5f;
        quint32 bits;
        std::memcpy(&bits, &scale, 4);
        file += le32(bits);
        const Run run = runTemplate(source, file);
        QVERIFY2(run.program, qPrintable(run.parseError.message));
        QVERIFY2(run.result.error.isEmpty(), qPrintable(run.result.error));
        const TemplateNode *header = node(run.result, QStringLiteral("header"));
        QVERIFY(header);
        QCOMPARE(header->start, 0);
        QCOMPARE(header->end, 16);
        QVERIFY(!header->field);
        QCOMPARE(node(run.result, QStringLiteral("header.magic"))->value, QStringLiteral("WPLS"));
        QCOMPARE(node(run.result, QStringLiteral("header.magic"))->type, QStringLiteral("char[4]"));
        const TemplateNode *version = node(run.result, QStringLiteral("header.version"));
        QCOMPARE(version->type, QStringLiteral("UInt16 LE"));
        QCOMPARE(version->value, QStringLiteral("3"));
        QCOMPARE(version->start, 4);
        QCOMPARE(node(run.result, QStringLiteral("header.delta"))->value, QStringLiteral("-2"));
        QCOMPARE(node(run.result, QStringLiteral("header.delta"))->type, QStringLiteral("Int16 LE"));
        const TemplateNode *count = node(run.result, QStringLiteral("header.count"));
        QCOMPARE(count->value, QStringLiteral("42 (0x2A)"));
        QCOMPARE(count->typeName, QStringLiteral("DWORD_T"));
        QCOMPARE(node(run.result, QStringLiteral("header.scale"))->value, QStringLiteral("1.5"));
        QCOMPARE(node(run.result, QStringLiteral("header.scale"))->type, QStringLiteral("Float32 LE"));
        QVERIFY(run.program->typeNames().contains(QStringLiteral("Header")));
    }

    void arraysEnumsAndAttributes()
    {
        const QString source = QStringLiteral(R"(
            enum <ushort> KIND { NONE, IMAGE = 5, SOUND };
            typedef uint OFFSET <format=hex>;
            string KindName(KIND &k) { return Str("kind %d", k); }
            KIND kind <read=KindName, comment="what follows">;
            OFFSET offsets[3];
            uchar data[20];
            DWORD flags <format=binary>;
        )");
        QByteArray file = le16(6) + le32(0x10) + le32(0x20) + le32(0x30) + QByteArray(20, 'x') + le32(5);
        const Run run = runTemplate(source, file);
        QVERIFY2(run.program, qPrintable(run.parseError.message));
        QVERIFY2(run.result.error.isEmpty(), qPrintable(run.result.error));
        const TemplateNode *kind = node(run.result, QStringLiteral("kind"));
        QCOMPARE(kind->value, QStringLiteral("kind 6"));
        QCOMPARE(kind->comment, QStringLiteral("what follows"));
        QCOMPARE(kind->type, QStringLiteral("UInt16 LE"));
        const TemplateNode *offsets = node(run.result, QStringLiteral("offsets"));
        QVERIFY(offsets);
        QCOMPARE(offsets->end - offsets->start, 12);
        QCOMPARE(node(run.result, QStringLiteral("offsets.offsets[1]"))->value, QStringLiteral("0x20"));
        const TemplateNode *data = node(run.result, QStringLiteral("data"));
        QVERIFY(data->value.startsWith(QStringLiteral("78 78 78")));
        QVERIFY(!node(run.result, QStringLiteral("data.data[0]"))); // bytes are not listed one by one
        QCOMPARE(node(run.result, QStringLiteral("flags"))->value, QStringLiteral("0b101"));
    }

    void enumNamesShowWithoutReadFunction()
    {
        const Run run = runTemplate(QStringLiteral("enum <uchar> E { A, B, C = 10 }; E e1; E e2; E e3;"),
                                    QByteArray("\x01\x0a\x07", 3));
        QVERIFY2(run.result.error.isEmpty(), qPrintable(run.result.error));
        QCOMPARE(node(run.result, QStringLiteral("e1"))->value, QStringLiteral("B (1)"));
        QCOMPARE(node(run.result, QStringLiteral("e2"))->value, QStringLiteral("C (10)"));
        QCOMPARE(node(run.result, QStringLiteral("e3"))->value, QStringLiteral("7"));
    }

    void bitfieldsShareTheirUnit()
    {
        const QString source = QStringLiteral(R"(
            struct FLAGS { ushort a : 3; ushort b : 5; ushort c : 8; uchar after; } f;
        )");
        // a = 5 (bits 0-2), b = 17 (bits 3-7), c = 0xAB
        const quint16 unit = quint16(5 | (17 << 3) | (0xAB << 8));
        const Run run = runTemplate(source, le16(unit) + QByteArray(1, 'z'));
        QVERIFY2(run.result.error.isEmpty(), qPrintable(run.result.error));
        QCOMPARE(node(run.result, QStringLiteral("f.a"))->value, QStringLiteral("5"));
        QCOMPARE(node(run.result, QStringLiteral("f.b"))->value, QStringLiteral("17 (0x11)"));
        QCOMPARE(node(run.result, QStringLiteral("f.c"))->value, QStringLiteral("171 (0xAB)"));
        QCOMPARE(node(run.result, QStringLiteral("f.c"))->type, QStringLiteral("Bits 8"));
        QCOMPARE(node(run.result, QStringLiteral("f.after"))->start, 2);
    }

    void controlFlowAndDuplicateNames()
    {
        // A chunk file: "CHNK" size data..., read until the end; the names repeat.
        const QString source = QStringLiteral(R"(
            BigEndian();
            struct CHUNK {
                char id[4];
                uint size;
                if (id == "TEXT")
                    char text[size];
                else
                    uchar data[size];
            };
            local int count = 0;
            while (!FEof()) {
                CHUNK chunk;
                count++;
            }
            Printf("%d chunks, second is %s with %u bytes\n", count, chunk[1].id, chunk[1].size);
            if (exists(chunk[1].text)) Printf("text: %s\n", chunk[1].text);
            if (!exists(chunk[0].text)) Printf("first has no text\n");
        )");
        const QByteArray file = "DATA" + be32(2) + "ab" + "TEXT" + be32(5) + "hello";
        const Run run = runTemplate(source, file);
        QVERIFY2(run.program, qPrintable(run.parseError.message));
        QVERIFY2(run.result.error.isEmpty(), qPrintable(run.result.error));
        QCOMPARE(run.result.output,
                 QStringList({QStringLiteral("2 chunks, second is TEXT with 5 bytes"), QStringLiteral("text: hello"),
                              QStringLiteral("first has no text")}));
        QVERIFY(node(run.result, QStringLiteral("chunk[0]")));
        QCOMPARE(node(run.result, QStringLiteral("chunk[1].text"))->value, QStringLiteral("hello"));
        QCOMPARE(node(run.result, QStringLiteral("chunk[1].size"))->type, QStringLiteral("UInt32 BE"));
        QVERIFY(run.result.bigEndian);
    }

    void structParametersSwitchAndFunctions()
    {
        const QString source = QStringLiteral(R"(
            int Twice(int x) { return x * 2; }
            void Fill(int &target) { target = 7; }
            struct RECORD (int kind) {
                switch (kind) {
                    case 1: uchar small; break;
                    case 2: ushort medium; break;
                    default: uint large;
                }
            };
            uchar kinds[3];
            local int i;
            for (i = 0; i < 3; i++)
                RECORD rec(kinds[i]);
            local int filled;
            Fill(filled);
            Printf("%d %d %x", Twice(21), filled, sizeof(rec[2]));
        )");
        const QByteArray file = QByteArray("\x01\x02\x03", 3) + "A" + le16(2) + le32(3);
        const Run run = runTemplate(source, file);
        QVERIFY2(run.program, qPrintable(run.parseError.message));
        QVERIFY2(run.result.error.isEmpty(), qPrintable(run.result.error));
        QCOMPARE(run.result.output, QStringList({QStringLiteral("42 7 4")}));
        QCOMPARE(node(run.result, QStringLiteral("rec[0].small"))->value, QStringLiteral("65 (0x41)"));
        QCOMPARE(node(run.result, QStringLiteral("rec[1].medium"))->value, QStringLiteral("2"));
        QCOMPARE(node(run.result, QStringLiteral("rec[2].large"))->start, 6);
    }

    void unionsStringsAndPositions()
    {
        const QString source = QStringLiteral(R"(
            union VALUE { uint asInt; float asFloat; uchar bytes[4]; } value;
            string name;
            wstring wide;
            FSeek(0);
            local uint again = ReadUInt(0);
            Printf("%u %d %s", again, startof(name), ReadString(startof(name)));
        )");
        const QByteArray file = le32(7) + QByteArray("abc\0", 4) + QByteArray("h\0i\0\0\0", 6);
        const Run run = runTemplate(source, file);
        QVERIFY2(run.result.error.isEmpty(), qPrintable(run.result.error));
        const TemplateNode *value = node(run.result, QStringLiteral("value"));
        QCOMPARE(value->end, 4);
        QCOMPARE(node(run.result, QStringLiteral("value.asFloat"))->start, 0);
        QCOMPARE(node(run.result, QStringLiteral("name"))->value, QStringLiteral("abc"));
        QCOMPARE(node(run.result, QStringLiteral("name"))->end, 8);
        QCOMPARE(node(run.result, QStringLiteral("wide"))->value, QStringLiteral("hi"));
        QCOMPARE(run.result.output, QStringList({QStringLiteral("7 4 abc")}));
    }

    void preprocessorAndIncludes()
    {
        const QString source = QStringLiteral(R"(
            //------------------------------------------------
            //--- 010 Editor v12.0 Binary Template
            //   File Mask: *.wpl;*.wpx
            //   ID Bytes: 57 50
            //------------------------------------------------
            #include "common.bt"
            #define COUNT 2
            #define SQUARE(x) ((x) * (x))
            #if defined(COUNT) && COUNT > 1
            WORD values[COUNT];
            #else
            WORD single;
            #endif
            local int sq = SQUARE(3);
            Printf("%d %d", sq, MAGIC);
        )");
        const auto include = [](const QString &name, const QString &) -> std::optional<QString> {
            if (name == QLatin1String("common.bt"))
                return QStringLiteral("#pragma once\n#define MAGIC 0x5057\n");
            return std::nullopt;
        };
        const Run run = runTemplate(source, le16(1) + le16(2), {}, include);
        QVERIFY2(run.program, qPrintable(run.parseError.message));
        QVERIFY2(run.result.error.isEmpty(), qPrintable(run.result.error));
        QVERIFY(node(run.result, QStringLiteral("values")));
        QVERIFY(!node(run.result, QStringLiteral("single")));
        QCOMPARE(run.result.output, QStringList({QStringLiteral("9 20567")}));
        QCOMPARE(run.program->fileMask(), QStringLiteral("*.wpl;*.wpx"));
        QCOMPARE(run.program->idBytes(), QStringLiteral("57 50"));
    }

    void aTypeIsAppliedAtAnOffset()
    {
        const QString source = QStringLiteral(R"(
            typedef struct _POINT { int x; int y; } POINT, *PPOINT;
            struct NOT_RUN { uchar never; };
            NOT_RUN topLevel; // the template's own declarations are not run for one type
        )");
        TemplateRunOptions options;
        options.start = 4;
        options.type = QStringLiteral("POINT");
        const Run run = runTemplate(source, le32(0) + le32(10) + le32(quint32(-20)), options);
        QVERIFY2(run.result.error.isEmpty(), qPrintable(run.result.error));
        QVERIFY(!node(run.result, QStringLiteral("topLevel")));
        const TemplateNode *point = node(run.result, QStringLiteral("POINT"));
        QVERIFY(point);
        QCOMPARE(point->start, 4);
        QCOMPARE(point->end, 12);
        QCOMPARE(node(run.result, QStringLiteral("POINT.y"))->value, QStringLiteral("-20"));
        QVERIFY(run.program->typeNames().contains(QStringLiteral("POINT")));
        QVERIFY(!run.program->typeNames().contains(QStringLiteral("PPOINT")));
    }

    void cLayoutAlignsFields()
    {
        const QString source = QStringLiteral(R"(
            struct S { char c; int i; short s; };
            #pragma pack(push, 1)
            struct P { char c; int i; };
            #pragma pack(pop)
        )");
        TemplateRunOptions options;
        options.alignFields = true;
        options.type = QStringLiteral("S");
        Run run = runTemplate(source, QByteArray(32, '\0'), options);
        QVERIFY2(run.result.error.isEmpty(), qPrintable(run.result.error));
        QCOMPARE(node(run.result, QStringLiteral("S.i"))->start, 4);
        QCOMPARE(node(run.result, QStringLiteral("S"))->end, 12); // padded to the alignment of int
        options.type = QStringLiteral("P");
        run = runTemplate(source, QByteArray(32, '\0'), options);
        QCOMPARE(node(run.result, QStringLiteral("P.i"))->start, 1);
        options.alignFields = false; // 010 packs every struct
        options.type = QStringLiteral("S");
        run = runTemplate(source, QByteArray(32, '\0'), options);
        QCOMPARE(node(run.result, QStringLiteral("S.i"))->start, 1);
        QCOMPARE(node(run.result, QStringLiteral("S"))->end, 7);
    }

    void sizeofOfFixedTypes()
    {
        const Run run = runTemplate(QStringLiteral(R"(
            typedef struct { uint a; ushort b[3]; } T;
            Printf("%d %d %d", sizeof(T), sizeof(DWORD), sizeof(int64));
        )"),
                                    QByteArray());
        QVERIFY2(run.result.error.isEmpty(), qPrintable(run.result.error));
        QCOMPARE(run.result.output, QStringList({QStringLiteral("10 4 8")}));
    }

    void syntaxErrorsNameTheLine()
    {
        Run run = runTemplate(QStringLiteral("uint a;\nstruct X {\n  uint b\n};\n"), QByteArray(8, '\0'));
        QVERIFY(!run.program);
        QCOMPARE(run.parseError.line, 4);
        QVERIFY2(run.parseError.message.contains(QLatin1String("';' expected")), qPrintable(run.parseError.message));
        QCOMPARE(run.parseError.file, QStringLiteral("test.bt"));

        run = runTemplate(QStringLiteral("#include \"missing.bt\"\n"), QByteArray());
        QVERIFY(!run.program);
        QVERIFY(run.parseError.message.contains(QLatin1String("missing.bt")));
    }

    void runtimeErrorsStopWithTheLine()
    {
        Run run = runTemplate(QStringLiteral("uint a;\nuint b;\n"), QByteArray(6, '\0'));
        QVERIFY(run.program);
        QVERIFY(run.result.error.contains(QLatin1String("past the end")));
        QCOMPARE(run.result.errorLine, 2);
        QVERIFY(node(run.result, QStringLiteral("a"))); // what was read before stays

        run = runTemplate(QStringLiteral("WriteUInt(0, 5);"), QByteArray(8, '\0'));
        QVERIFY(run.result.error.contains(QLatin1String("only read")));

        run = runTemplate(QStringLiteral("uint a;\na = 5;"), QByteArray(8, '\0'));
        QVERIFY(run.result.error.contains(QLatin1String("changing the file")));

        run = runTemplate(QStringLiteral("Frobnicate();"), QByteArray());
        QVERIFY(run.result.error.contains(QLatin1String("Unknown function Frobnicate")));
    }

    void endlessLoopsStopAtTheStepLimit()
    {
        TemplateRunOptions options;
        options.maxSteps = 10000;
        const Run run = runTemplate(QStringLiteral("local int i; while (true) { i++; }"), QByteArray(), options);
        QVERIFY(!run.result.complete);
        QVERIFY(run.result.error.contains(QLatin1String("steps")));
    }

    void thePartLimitKeepsWhatWasRead()
    {
        TemplateRunOptions options;
        options.maxNodes = 50;
        const Run run = runTemplate(QStringLiteral("while (!FEof()) uchar b;"), QByteArray(1000, 'a'), options);
        QVERIFY(!run.result.complete);
        QVERIFY(run.result.error.isEmpty());
        QCOMPARE(run.result.nodes.size(), size_t(50));
    }

    // Found by fuzzing: "((((", "{{{{" and long chains ran the parser or the interpreter out of
    // stack. Now a syntax error; ordinary nesting still works.
    void deepNestingIsASyntaxError()
    {
        const QStringList hostile = {
            QStringLiteral("local int i = ") + QString(5000, u'(') + u'1' + QString(5000, u')') + u';',
            QString(3000, u'{') + QString(3000, u'}'),
            QStringLiteral("local int i = 1") + QStringLiteral(" + 1").repeated(20000) + u';',
            QStringLiteral("local int a; a") + QStringLiteral(" = a").repeated(5000) + u';',
            QStringLiteral("local int i = ") + QStringLiteral("- ").repeated(5000) + u'1' + u';',
        };
        for (const QString &source : hostile) {
            BinaryTemplate::ParseError error;
            QVERIFY(!BinaryTemplate::parse(source, QStringLiteral("x.bt"), {}, &error));
            QVERIFY2(error.message.contains(QStringLiteral("too deeply")), qPrintable(error.message));
        }
        const Run run = runTemplate(QStringLiteral("local int i = ((((((1 + 2) * 3))))) + 1") + QStringLiteral(" + 1").repeated(300)
                                        + QStringLiteral(";\nuchar b[i - 309];"),
                                    QByteArray("ab", 2));
        QVERIFY2(run.parseError.message.isEmpty(), qPrintable(run.parseError.message));
        QCOMPARE(run.result.nodes.size(), size_t(1));
    }

    void cancellingStopsTheRun()
    {
        const auto program = BinaryTemplate::parse(QStringLiteral("local int i; while (true) i++;"), QStringLiteral("x.bt"));
        QVERIFY(program);
        std::atomic_bool cancelled = true;
        const TemplateResult result = program->run(0, [](qint64, qint64) { return QByteArray(); }, cancelled);
        QVERIFY(result.cancelled);
    }

    void constantsAreNotReadFromTheFile()
    {
        const Run run = runTemplate(QStringLiteral("const int COUNT = 2;\nstruct S { const char *name; };\nuchar b[COUNT];"),
                                    QByteArray("ab", 2));
        QVERIFY2(run.result.error.isEmpty(), qPrintable(run.result.error));
        QVERIFY(!node(run.result, QStringLiteral("COUNT")));
        QCOMPARE(node(run.result, QStringLiteral("b"))->start, 0);
        QCOMPARE(node(run.result, QStringLiteral("b"))->end, 2);
    }

    void fileMaskAndIdBytes()
    {
        QVERIFY(BinaryTemplate::matchesFileMask(QStringLiteral("*.zip;*.jar"), QStringLiteral("/x/Archive.ZIP")));
        QVERIFY(BinaryTemplate::matchesFileMask(QStringLiteral("*.jar, *.zip"), QStringLiteral("a.zip")));
        QVERIFY(!BinaryTemplate::matchesFileMask(QStringLiteral("*.zip"), QStringLiteral("a.zip.txt")));
        QVERIFY(!BinaryTemplate::matchesFileMask(QStringLiteral("*.*;*"), QStringLiteral("a.zip"))); // not for every file
        QVERIFY(BinaryTemplate::matchesFileMask(QStringLiteral("NTUSER.DAT"), QStringLiteral("ntuser.dat")));
        const QByteArray head("PK\x03\x04rest", 8);
        QVERIFY(BinaryTemplate::matchesIdBytes(QStringLiteral("50 4B 03 04"), head));
        QVERIFY(BinaryTemplate::matchesIdBytes(QStringLiteral("504B??04"), head));
        QVERIFY(BinaryTemplate::matchesIdBytes(QStringLiteral("FF D8, 50 4B"), head));
        QVERIFY(!BinaryTemplate::matchesIdBytes(QStringLiteral("50 4C"), head));
        QVERIFY(!BinaryTemplate::matchesIdBytes(QStringLiteral("50 4B 03 04 72 65 73 74 00"), head)); // longer than the file
        QVERIFY(!BinaryTemplate::matchesIdBytes(QStringLiteral("5"), head));
        QVERIFY(!BinaryTemplate::matchesIdBytes(QString(), head));
        const auto [mask, id] = BinaryTemplate::readHeader(QStringLiteral("//   File Mask: *.png\n//  ID Bytes: 89 50 4E 47\nstruct X {};"));
        QCOMPARE(mask, QStringLiteral("*.png"));
        QCOMPARE(id, QStringLiteral("89 50 4E 47"));
    }

    void zipTemplateOnRealArchives_data();
    void zipTemplateOnRealArchives();

    void macrosFromCHeaders()
    {
        const QString source = QStringLiteral(R"(
            #ifndef HEADER_H
            #define HEADER_H
            #define MAX_NAME 8
            typedef struct tagENTRY {
                unsigned long long id;
                char name[MAX_NAME];
                struct tagENTRY *next;
                void (*callback)(int, char *);
            } ENTRY, *PENTRY;
            #endif
        )");
        TemplateRunOptions options;
        options.type = QStringLiteral("ENTRY");
        const Run run = runTemplate(source, QByteArray(40, '\x01'), options);
        QVERIFY2(run.program, qPrintable(run.parseError.message));
        QVERIFY2(run.result.error.isEmpty(), qPrintable(run.result.error));
        QCOMPARE(node(run.result, QStringLiteral("ENTRY.next"))->start, 16);
        QCOMPARE(node(run.result, QStringLiteral("ENTRY.next"))->typeName, QStringLiteral("tagENTRY*"));
        QCOMPARE(node(run.result, QStringLiteral("ENTRY.callback"))->start, 24);
        QCOMPARE(node(run.result, QStringLiteral("ENTRY"))->end, 32);
    }
};

// assets-test/templates/ZIP.bt: a template written the way 010's are (header comment, enums,
// bitfields with read functions, a loop over signatures, FindFirst for streamed entries).
void TestBinaryTemplate::zipTemplateOnRealArchives_data()
{
    QTest::addColumn<QString>("archive");
    QTest::addColumn<QString>("output");
    QTest::addColumn<QString>("firstName");
    QTest::newRow("mixed") << QStringLiteral("archives/mixed.zip") << QStringLiteral("5 files, 5 directory entries")
                           << QStringLiteral("readme.txt (STORED)");
    QTest::newRow("streamed") << QStringLiteral("binary-formats/streamed.zip") << QStringLiteral("2 files, 2 directory entries")
                              << QStringLiteral("first.txt (DEFLATED)");
}

void TestBinaryTemplate::zipTemplateOnRealArchives()
{
    QFETCH(QString, archive);
    QFETCH(QString, output);
    QFETCH(QString, firstName);
    const QString dir = QStringLiteral(WPLUS_TEST_ASSETS_DIR);
    QFile templateFile(dir + QStringLiteral("/templates/ZIP.bt"));
    QVERIFY(templateFile.open(QIODevice::ReadOnly));
    QFile file(dir + QLatin1Char('/') + archive);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray bytes = file.readAll();
    const Run run = runTemplate(QString::fromUtf8(templateFile.readAll()), bytes);
    QVERIFY2(run.program, qPrintable(QStringLiteral("line %1: %2").arg(run.parseError.line).arg(run.parseError.message)));
    QVERIFY2(run.result.error.isEmpty(), qPrintable(QStringLiteral("line %1: %2").arg(run.result.errorLine).arg(run.result.error)));
    QCOMPARE(run.result.output, QStringList({output}));
    QCOMPARE(run.program->fileMask(), QStringLiteral("*.zip;*.jar;*.apk"));
    const TemplateNode *first = node(run.result, QStringLiteral("file[0]"));
    QVERIFY(first);
    QCOMPARE(first->value, firstName);
    QCOMPARE(node(run.result, QStringLiteral("file[0].signature"))->value, QStringLiteral("PK\x03\x04"));
    QVERIFY(node(run.result, QStringLiteral("file[0].time"))->value.contains(QLatin1Char(':')));
    QVERIFY(node(run.result, QStringLiteral("end")));
    QCOMPARE(node(run.result, QStringLiteral("end"))->end, bytes.size());
}

QTEST_GUILESS_MAIN(TestBinaryTemplate)
#include "tst_binarytemplate.moc"
