#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QString>

#include <atomic>
#include <functional>
#include <optional>
#include <vector>

namespace wplus::X86 {

// Our own x86/x64 instruction decoder for View > Disassembly: one instruction at a
// time, Intel syntax like objdump -M intel (lower case, "dword ptr", hexadecimal numbers).
// Covers the general-purpose instructions, system instructions, x87, MMX, SSE to SSE4.2, AES,
// SHA, BMI, VEX (AVX, AVX2, FMA) and the length of EVEX (AVX-512) instructions; anything else
// it does not know either has a known length (VEX/EVEX: shown as unknown) or is one byte of
// data, so a linear sweep never stalls.

enum class Mode { Bits16 = 16, Bits32 = 32, Bits64 = 64 };

enum class Flow : quint8 {
    Next,   // goes on with the next instruction
    Jump,   // jmp: does not come back
    Branch, // conditional jump, loop, jrcxz: either the target or the next instruction
    Call,
    Return, // ret, iret, sysret
    Stop,   // hlt, int3, ud2: the code ends here
};

struct Instruction
{
    int length = 1;
    // False for bytes that are no instruction (length 1, "db 0x..") and for VEX/EVEX
    // instructions this decoder does not know (their length is right).
    bool valid = false;
    Flow flow = Flow::Next;
    std::optional<quint64> target;        // where a direct jump or call goes
    std::optional<quint64> memoryAddress; // an absolute or RIP-relative memory operand
    std::optional<quint64> immediate;     // a 16/32/64-bit constant (often an address in 32-bit code)
    QString mnemonic;                     // "mov", "rep movsb", "lock cmpxchg"
    QString operands;                     // "eax, dword ptr [rbp-0x14]"

    QString text() const { return operands.isEmpty() ? mnemonic : mnemonic + QLatin1Char(' ') + operands; }
};

// Decodes the instruction at `data` (at most `available` bytes, of which 15 are enough) that
// lies at `address`. Without `withText` only length, flow, target and memoryAddress are set
// (for sweeping millions of instructions).
WPLUS_CORE_EXPORT Instruction decode(const uchar *data, qint64 available, quint64 address, Mode mode,
                                     bool withText = true);

// One instruction of a linear sweep.
struct Swept
{
    quint32 offset = 0; // from the sweep's start
    quint8 length = 1;
    Flow flow = Flow::Next;
    bool valid = false;
};

// Decodes [start, end) of a file one instruction after the other (a linear sweep, like
// objdump), `address` being the address of `start`. An instruction never runs over an
// anchor (sorted offsets: entry point, functions, where the user asked): the bytes before
// it become single data bytes and the sweep starts again at the anchor. `read(position,
// length)` returns the file's bytes. Empty when cancelled. At most 4 GB.
WPLUS_CORE_EXPORT std::vector<Swept> sweep(const std::function<QByteArray(qint64, qint64)> &read, qint64 start,
                                           qint64 end, quint64 address, Mode mode,
                                           const std::vector<qint64> &anchors = {},
                                           const std::atomic_bool *cancelled = nullptr);

} // namespace wplus::X86
