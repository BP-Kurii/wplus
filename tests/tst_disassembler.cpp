#include "core/ExecutableMap.h"
#include "core/ProgramSymbols.h"
#include "core/X86Disassembler.h"

#include <QFile>
#include <QRandomGenerator>
#include <QTest>

using namespace wplus;

namespace {

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QString asset(const QString &name)
{
    return QStringLiteral(WPLUS_TEST_ASSETS_DIR "/") + name;
}

std::function<QByteArray(qint64, qint64)> reader(const QByteArray &bytes)
{
    return [bytes](qint64 at, qint64 length) {
        return at < 0 || at >= bytes.size() ? QByteArray() : bytes.mid(at, length);
    };
}

X86::Instruction decodeHex(const char *hex, X86::Mode mode, quint64 address = 0x1000)
{
    const QByteArray bytes = QByteArray::fromHex(hex);
    return X86::decode(reinterpret_cast<const uchar *>(bytes.constData()), bytes.size(), address, mode);
}

const ProgramSymbol *symbolAt(const std::vector<ProgramSymbol> &symbols, quint64 address)
{
    for (const ProgramSymbol &s : symbols)
        if (s.address == address)
            return &s;
    return nullptr;
}

} // namespace

class DisassemblerTest : public QObject
{
    Q_OBJECT

private slots:
    void instructions_data();
    void instructions();
    void flowAndTargets();
    void invalidBytes();
    void shapeMatchesText();
    void sweepResynchronizesAtAnchors();
    void programFacts();
    void programListing();
    void dumpForComparison();
};

// Checked against objdump -M intel (same lengths, same meaning; our spelling).
void DisassemblerTest::instructions_data()
{
    QTest::addColumn<int>("bits");
    QTest::addColumn<QByteArray>("hex");
    QTest::addColumn<QString>("text");
    const auto row = [](int bits, const char *hex, const char *text) {
        QTest::addRow("%d: %s", bits, hex) << bits << QByteArray(hex) << QString::fromLatin1(text);
    };
    // general purpose, 64-bit
    row(64, "55", "push rbp");
    row(64, "4889e5", "mov rbp, rsp");
    row(64, "488b4424f8", "mov rax, qword ptr [rsp-0x8]");
    row(64, "8b0d78563412", "mov ecx, dword ptr [rip+0x12345678]");
    row(64, "488d05f9ffffff", "lea rax, [rip-0x7]");
    row(64, "0f8400010000", "je 0x1106");
    row(64, "c20800", "ret 0x8");
    row(64, "ff15f0ffffff", "call qword ptr [rip-0x10]");
    row(64, "ffe0", "jmp rax");
    row(64, "4883ec28", "sub rsp, 0x28");
    row(64, "48c7c0ffffffff", "mov rax, 0xffffffffffffffff");
    row(64, "48b88877665544332211", "mov rax, 0x1122334455667788");
    row(64, "66b83412", "mov ax, 0x1234");
    row(64, "4531c0", "xor r8d, r8d");
    row(64, "40b641", "mov sil, 0x41");
    row(64, "b4ff", "mov ah, 0xff");
    row(64, "f3a4", "rep movsb");
    row(64, "f348ab", "rep stosq");
    row(64, "f3a6", "repe cmpsb");
    row(64, "f2ae", "repne scasb");
    row(64, "f00fb10a", "lock cmpxchg dword ptr [rdx], ecx");
    row(64, "4990", "xchg r8, rax");
    row(64, "f390", "pause");
    row(64, "660f1f440000", "nop word ptr [rax+rax]");
    row(64, "64488b042528000000", "mov rax, qword ptr fs:[0x28]");
    row(64, "480fbfc0", "movsx rax, ax");
    row(64, "480f44c1", "cmove rax, rcx");
    row(64, "0f95c0", "setne al");
    row(64, "f30fb8c1", "popcnt eax, ecx");
    row(64, "f30fbcc1", "tzcnt eax, ecx");
    row(64, "0fbcc1", "bsf eax, ecx");
    row(64, "490fc8", "bswap r8");
    row(64, "0f20c0", "mov rax, cr0");
    row(64, "67e3fe", "jecxz 0x1001");
    row(64, "f2e800000000", "bnd call 0x1006");
    row(64, "c7f800000000", "xbegin 0x1006");
    row(64, "f30f1efa", "endbr64");
    row(64, "0f01d0", "xgetbv");
    row(64, "480fc70f", "cmpxchg16b xmmword ptr [rdi]");
    row(64, "f30faec8", "rdgsbase eax");
    // SSE and friends
    row(64, "f20f1005f0000000", "movsd xmm0, qword ptr [rip+0xf0]");
    row(64, "660f6fc1", "movdqa xmm0, xmm1");
    row(64, "660fd6c0", "movq xmm0, xmm0");
    row(64, "660f3a0fc108", "palignr xmm0, xmm1, 0x8");
    row(64, "f20f38f1c1", "crc32 eax, ecx");
    row(64, "0f38f00f", "movbe ecx, dword ptr [rdi]");
    row(64, "0f71d002", "psrlw mm0, 0x2");
    row(64, "660f73d808", "psrldq xmm0, 0x8");
    row(64, "f20fc2ca06", "cmpnlesd xmm1, xmm2");
    // VEX, EVEX
    row(64, "c5f877", "vzeroupper");
    row(64, "c5f9efc0", "vpxor xmm0, xmm0, xmm0");
    row(64, "c5fd6f0e", "vmovdqa ymm1, ymmword ptr [rsi]");
    row(64, "c4e2f9b70a", "vfmsubadd231pd xmm1, xmm0, xmmword ptr [rdx]");
    row(64, "c4e278f2c1", "andn eax, eax, ecx");
    row(64, "c4e3794a0110", "vblendvps xmm0, xmm0, xmmword ptr [rcx], xmm1");
    row(64, "62f17c48100f", "vmovups zmm1, zmmword ptr [rdi]");
    row(64, "62f1fe486f07", "vmovdqu64 zmm0, zmmword ptr [rdi]");
    row(64, "c5f893cb", "kmovw ecx, k3");
    // x87
    row(64, "dec9", "fmulp st(1), st");
    row(64, "dd5df8", "fstp qword ptr [rbp-0x8]");
    row(64, "d8c1", "fadd st, st(1)");
    row(64, "dfe0", "fnstsw ax");
    // 32-bit
    row(32, "8b4508", "mov eax, dword ptr [ebp+0x8]");
    row(32, "a100104000", "mov eax, dword ptr [0x401000]");
    row(32, "60", "pushad");
    row(32, "06", "push es");
    row(32, "9a785634120000", "call 0x0:0x12345678");
    row(32, "ff15c0204000", "call dword ptr [0x4020c0]");
    row(32, "8b0485c0204000", "mov eax, dword ptr [eax*4+0x4020c0]");
    row(32, "6687c8", "xchg ax, cx");
    row(32, "678b07", "mov eax, dword ptr [bx]");
    row(32, "cd80", "int 0x80");
    row(32, "c5f877", "vzeroupper");
    // 16-bit
    row(16, "8b4604", "mov ax, word ptr [bp+0x4]");
    row(16, "8b4202", "mov ax, word ptr [bp+si+0x2]");
    row(16, "8b0e3412", "mov cx, word ptr [0x1234]");
    row(16, "66b8ffffffff", "mov eax, 0xffffffff");
    row(16, "e8fdff", "call 0x1000");
    row(16, "9a34127856", "call 0x5678:0x1234");
    row(16, "268a07", "mov al, byte ptr es:[bx]");
}

void DisassemblerTest::instructions()
{
    QFETCH(int, bits);
    QFETCH(QByteArray, hex);
    QFETCH(QString, text);
    const X86::Instruction ins = decodeHex(hex.constData(), X86::Mode(bits));
    QVERIFY(ins.valid);
    QCOMPARE(ins.length, int(hex.size() / 2));
    QCOMPARE(ins.text(), text);
}

void DisassemblerTest::flowAndTargets()
{
    X86::Instruction ins = decodeHex("e8fb0f0000", X86::Mode::Bits64, 0x401000);
    QCOMPARE(ins.flow, X86::Flow::Call);
    QCOMPARE(ins.target, std::optional<quint64>(0x402000));
    ins = decodeHex("75fe", X86::Mode::Bits32, 0x401000);
    QCOMPARE(ins.flow, X86::Flow::Branch);
    QCOMPARE(ins.target, std::optional<quint64>(0x401000));
    QCOMPARE(decodeHex("e9fbffffff", X86::Mode::Bits32, 0x401000).flow, X86::Flow::Jump);
    QCOMPARE(decodeHex("ffe0", X86::Mode::Bits64).flow, X86::Flow::Jump);
    QVERIFY(!decodeHex("ffe0", X86::Mode::Bits64).target);
    QCOMPARE(decodeHex("c3", X86::Mode::Bits64).flow, X86::Flow::Return);
    QCOMPARE(decodeHex("cf", X86::Mode::Bits32).flow, X86::Flow::Return);
    QCOMPARE(decodeHex("cc", X86::Mode::Bits64).flow, X86::Flow::Stop);
    QCOMPARE(decodeHex("0f0b", X86::Mode::Bits64).flow, X86::Flow::Stop);
    QCOMPARE(decodeHex("e2fe", X86::Mode::Bits64).flow, X86::Flow::Branch);
    QCOMPARE(decodeHex("4889e5", X86::Mode::Bits64).flow, X86::Flow::Next);
    // a 16-bit target wraps around
    QCOMPARE(decodeHex("e9fdff", X86::Mode::Bits16, 0).target, std::optional<quint64>(0));
    // memory operands: RIP-relative, absolute, moffs; constants
    QCOMPARE(decodeHex("488b0510000000", X86::Mode::Bits64, 0x1000).memoryAddress, std::optional<quint64>(0x1017));
    QCOMPARE(decodeHex("ff15c0204000", X86::Mode::Bits32).memoryAddress, std::optional<quint64>(0x4020c0));
    QCOMPARE(decodeHex("a100104000", X86::Mode::Bits32).memoryAddress, std::optional<quint64>(0x401000));
    QVERIFY(!decodeHex("8b4508", X86::Mode::Bits32).memoryAddress);
    QCOMPARE(decodeHex("6800204000", X86::Mode::Bits32).immediate, std::optional<quint64>(0x402000));
}

void DisassemblerTest::invalidBytes()
{
    // nothing, truncated, invalid in 64-bit mode, unknown map
    X86::Instruction ins = X86::decode(nullptr, 0, 0, X86::Mode::Bits64);
    QVERIFY(!ins.valid);
    QCOMPARE(ins.length, 1);
    ins = decodeHex("e800", X86::Mode::Bits64);
    QVERIFY(!ins.valid);
    QCOMPARE(ins.length, 1);
    QCOMPARE(ins.text(), QStringLiteral("db 0xe8"));
    QVERIFY(!decodeHex("06", X86::Mode::Bits64).valid);
    QVERIFY(decodeHex("06", X86::Mode::Bits32).valid);
    QVERIFY(!decodeHex("0f0f", X86::Mode::Bits64).valid);
    QVERIFY(!decodeHex("8ef8", X86::Mode::Bits64).valid); // segment register 7
    // more than 15 bytes of prefixes
    QVERIFY(!decodeHex("66666666666666666666666666666690", X86::Mode::Bits64).valid);
    // an unknown VEX instruction keeps its length, so the sweep stays in step
    ins = decodeHex("c4e379ff00112233", X86::Mode::Bits64); // VEX 0F3A FF: not an instruction we know
    QVERIFY(!ins.valid);
    QCOMPARE(ins.length, 6);
}

// Without text the decoder must take exactly the same path (lengths, flow, targets).
void DisassemblerTest::shapeMatchesText()
{
    QRandomGenerator random(147);
    QByteArray bytes(200000, Qt::Uninitialized);
    for (char &c : bytes)
        c = char(random.bounded(256));
    const auto *data = reinterpret_cast<const uchar *>(bytes.constData());
    for (X86::Mode mode : {X86::Mode::Bits16, X86::Mode::Bits32, X86::Mode::Bits64}) {
        int invalid = 0;
        for (qint64 at = 0; at < bytes.size();) {
            const X86::Instruction full = X86::decode(data + at, bytes.size() - at, quint64(at), mode);
            const X86::Instruction shape = X86::decode(data + at, bytes.size() - at, quint64(at), mode, false);
            QCOMPARE(shape.length, full.length);
            QCOMPARE(shape.valid, full.valid);
            QCOMPARE(shape.flow, full.flow);
            QCOMPARE(shape.target, full.target);
            QCOMPARE(shape.memoryAddress, full.memoryAddress);
            QVERIFY(full.length >= 1 && full.length <= 15);
            QVERIFY(!full.text().isEmpty());
            invalid += full.valid ? 0 : 1;
            at += full.length;
        }
        QVERIFY2(invalid < bytes.size() / 10, qPrintable(QString::number(invalid))); // random bytes are mostly code
    }
}

void DisassemblerTest::sweepResynchronizesAtAnchors()
{
    // mov eax, 0x90909090; ret  -- an anchor at byte 2 (inside the mov) cuts it into bytes
    const QByteArray bytes = QByteArray::fromHex("b890909090c3");
    std::vector<X86::Swept> swept = X86::sweep(reader(bytes), 0, bytes.size(), 0x1000, X86::Mode::Bits32);
    QCOMPARE(swept.size(), size_t(2));
    QCOMPARE(swept[0].length, quint8(5));
    QCOMPARE(swept[1].flow, X86::Flow::Return);
    swept = X86::sweep(reader(bytes), 0, bytes.size(), 0x1000, X86::Mode::Bits32, {2});
    QCOMPARE(swept.size(), size_t(6)); // db 0xb8, db 0x90, nop, nop, nop, ret
    QVERIFY(!swept[0].valid);
    QCOMPARE(swept[1].offset, quint32(1));
    QCOMPARE(swept[2].offset, quint32(2));
    QVERIFY(swept[2].valid);
    QCOMPARE(swept[5].flow, X86::Flow::Return);
    // a start in the middle of the file, a range larger than one read
    QByteArray big(3 * 1024 * 1024 + 7, '\x90');
    big[big.size() - 1] = '\xc3';
    swept = X86::sweep(reader(big), 5, big.size(), 0, X86::Mode::Bits64);
    QCOMPARE(qint64(swept.size()), qint64(big.size() - 5));
    QCOMPARE(swept.back().flow, X86::Flow::Return);
    // cancelled: nothing
    std::atomic_bool cancelled{true};
    QVERIFY(X86::sweep(reader(big), 0, big.size(), 0, X86::Mode::Bits64, {}, &cancelled).empty());
}

void DisassemblerTest::programFacts()
{
    // PE32 with imports and an export
    QByteArray file = readFile(asset(QStringLiteral("disassembly/calls32.exe")));
    QVERIFY(!file.isEmpty());
    std::optional<ExecutableMap> map = readExecutableMap(reader(file), file.size());
    QVERIFY(map);
    QCOMPARE(map->machine, QStringLiteral("x86"));
    QCOMPARE(map->entryPoint, std::optional<quint64>(0x401000));
    for (const ExecutableRegion &region : map->regions)
        QCOMPARE(region.code, region.name == QLatin1String(".text"));
    std::vector<ProgramSymbol> symbols = readProgramSymbols(reader(file), file.size(), *map);
    QVERIFY(symbolAt(symbols, 0x401000));
    QCOMPARE(symbolAt(symbols, 0x401000)->name, QStringLiteral("entry"));
    QVERIFY(symbolAt(symbols, 0x401030));
    QCOMPARE(symbolAt(symbols, 0x401030)->name, QStringLiteral("Helper"));
    QVERIFY(symbolAt(symbols, 0x403034));
    QCOMPARE(symbolAt(symbols, 0x403034)->name, QStringLiteral("KERNEL32.dll!CreateFileW"));
    QCOMPARE(symbolAt(symbols, 0x403038)->name, QStringLiteral("KERNEL32.dll!ExitProcess"));
    QVERIFY(std::is_sorted(symbols.begin(), symbols.end(), [](const ProgramSymbol &a, const ProgramSymbol &b) {
        return a.address < b.address;
    }));

    // PE32+
    file = readFile(asset(QStringLiteral("disassembly/calls64.dll")));
    map = readExecutableMap(reader(file), file.size());
    QVERIFY(map);
    QCOMPARE(map->machine, QStringLiteral("x64"));
    symbols = readProgramSymbols(reader(file), file.size(), *map);
    QCOMPARE(symbolAt(symbols, 0x180001020)->name, QStringLiteral("DoWork"));
    QCOMPARE(symbolAt(symbols, 0x180003040)->name, QStringLiteral("KERNEL32.dll!CreateFileW"));

    // ELF64 with a symbol table: the real name wins over "entry"
    file = readFile(asset(QStringLiteral("disassembly/symbols.elf")));
    map = readExecutableMap(reader(file), file.size());
    QVERIFY(map);
    QCOMPARE(map->machine, QStringLiteral("x64"));
    QCOMPARE(map->entryPoint, std::optional<quint64>(0x400100));
    symbols = readProgramSymbols(reader(file), file.size(), *map);
    QCOMPARE(symbols.size(), size_t(2));
    QCOMPARE(symbolAt(symbols, 0x400100)->name, QStringLiteral("_start"));
    QCOMPARE(symbolAt(symbols, 0x400110)->name, QStringLiteral("func"));
    bool textIsCode = false;
    for (const ExecutableRegion &region : map->regions)
        textIsCode |= region.name == QLatin1String(".text") && region.code;
    QVERIFY(textIsCode);

    // a stripped ELF: only the entry point; Mach-O: machine and entry
    file = readFile(asset(QStringLiteral("binary-formats/hello.elf")));
    map = readExecutableMap(reader(file), file.size());
    QVERIFY(map);
    symbols = readProgramSymbols(reader(file), file.size(), *map);
    QCOMPARE(symbols.size(), size_t(1));
    QCOMPARE(symbols[0].name, QStringLiteral("entry"));
    QCOMPARE(symbols[0].address, quint64(0x401000));
    file = readFile(asset(QStringLiteral("binary-formats/tool.macho")));
    map = readExecutableMap(reader(file), file.size());
    QVERIFY(map);
    QVERIFY(!map->machine.isEmpty());
}

void DisassemblerTest::programListing()
{
    const QByteArray file = readFile(asset(QStringLiteral("disassembly/calls64.dll")));
    const std::optional<ExecutableMap> map = readExecutableMap(reader(file), file.size());
    QVERIFY(map);
    const ExecutableRegion *text = nullptr;
    for (const ExecutableRegion &region : map->regions)
        if (region.name == QLatin1String(".text"))
            text = &region;
    QVERIFY(text);
    const std::vector<X86::Swept> swept = X86::sweep(reader(file), text->fileOffset, text->fileOffset + text->fileSize,
                                                     text->address, X86::Mode::Bits64);
    QStringList lines;
    for (const X86::Swept &s : swept) {
        const QByteArray bytes = file.mid(text->fileOffset + s.offset, s.length);
        const X86::Instruction ins = X86::decode(reinterpret_cast<const uchar *>(bytes.constData()), bytes.size(),
                                                 text->address + s.offset, X86::Mode::Bits64);
        QVERIFY(ins.valid);
        QCOMPARE(int(s.length), ins.length);
        lines << ins.text();
    }
    QCOMPARE(lines.mid(0, 6), QStringList({QStringLiteral("sub rsp, 0x28"), QStringLiteral("lea rcx, [rip+0xff5]"),
                                           QStringLiteral("call qword ptr [rip+0x202f]"), QStringLiteral("call 0x180001020"),
                                           QStringLiteral("add rsp, 0x28"), QStringLiteral("ret")}));
    QCOMPARE(lines.last(), QStringLiteral("ret"));
}

// Opt-in, for comparing with objdump while working on the decoder:
// WPLUS_DISASSEMBLE="<file>,<offset>,<size>,<address>,<bits>,<output>" writes one line per
// instruction: address, length, text.
void DisassemblerTest::dumpForComparison()
{
    const QStringList spec = qEnvironmentVariable("WPLUS_DISASSEMBLE").split(QLatin1Char(','));
    if (spec.size() != 6)
        QSKIP("set WPLUS_DISASSEMBLE to compare with objdump");
    QFile file(spec[0]);
    QVERIFY(file.open(QIODevice::ReadOnly));
    file.seek(spec[1].toLongLong(nullptr, 0));
    const QByteArray bytes = file.read(spec[2].toLongLong(nullptr, 0));
    const quint64 base = spec[3].toULongLong(nullptr, 0);
    const X86::Mode mode = spec[4] == QLatin1String("16") ? X86::Mode::Bits16
                         : spec[4] == QLatin1String("32") ? X86::Mode::Bits32 : X86::Mode::Bits64;
    QFile out(spec[5]);
    QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
    const auto *data = reinterpret_cast<const uchar *>(bytes.constData());
    for (qint64 at = 0; at < bytes.size();) {
        const X86::Instruction ins = X86::decode(data + at, bytes.size() - at, base + quint64(at), mode);
        out.write(QStringLiteral("%1\t%2\t%3\n").arg(base + quint64(at), 0, 16).arg(ins.length).arg(ins.text()).toUtf8());
        at += ins.length;
    }
}

QTEST_GUILESS_MAIN(DisassemblerTest)
#include "tst_disassembler.moc"
