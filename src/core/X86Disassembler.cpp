#include "X86Disassembler.h"

#include <QStringList>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string_view>

namespace wplus::X86 {

namespace {

// Table notation (like the opcode maps of Intel's manual):
//   names: "a/b/c" by operand size 16/32/64 ("a/b": 16 and 32/64; with ByW: by REX.W/VEX.W),
//          "a|b" memory|register form, "a^b" without|with F3, "#n" group n, "@..." special.
//   operands, comma separated; "x|y" memory|register form:
//     E/G/R general register (R: register only) or memory, M memory only, V/W/U vector
//     register (U: register only), H the VEX.vvvv vector register (left out without VEX),
//     B the VEX.vvvv general register, P/Q/N MMX, S segment, C/D control/debug register,
//     Z register in the opcode, I immediate, J relative target, O absolute address, A far
//     pointer, L register in an immediate's high nibble, X0 the implicit xmm0.
//   size letters: b w d q (1 2 4 8 bytes), v operand size, y 32/64 by W, z 16/32,
//     r native (32/64), t 10, o 16 bytes, x full vector (xmm/ymm/zmm), h/r/e half/quarter/
//     eighth of it, p far pointer, a bound pair.
enum Flags : quint16 {
    D64 = 1 << 0,     // 64-bit operand size by default in 64-bit mode (push, pop)
    F64 = 1 << 1,     // always 64-bit in 64-bit mode (near jumps and calls, ret)
    I64 = 1 << 2,     // invalid in 64-bit mode
    VexOnly = 1 << 3, // only VEX-encoded; the name is complete ("andn", "vbroadcastss")
    NoVex = 1 << 4,   // never VEX-encoded (MMX)
    ByW = 1 << 5,     // "a/b" by REX.W / VEX.W
    EvexOnly = 1 << 6, // only EVEX-encoded (AVX-512); the name is complete
    Predicate = 1 << 7, // vpcmp: the immediate becomes part of the name (vpcmpltub)
};

struct Entry
{
    const char *name = nullptr;
    const char *ops = "";
    quint16 flags = 0;
};

#define ALU(n) {n, "Eb,Gb"}, {n, "Ev,Gv"}, {n, "Gb,Eb"}, {n, "Gv,Ev"}, {n, "AL,Ib"}, {n, "rAX,Iz"}
#define X4(e) e, e, e, e
#define X8(e) X4(e), X4(e)

const Entry kOne[] = {
    ALU("add"), {"push", "ES", I64}, {"pop", "ES", I64},
    ALU("or"), {"push", "CS", I64}, {"@0f"},
    ALU("adc"), {"push", "SS", I64}, {"pop", "SS", I64},
    ALU("sbb"), {"push", "DS", I64}, {"pop", "DS", I64},
    ALU("and"), {"@prefix"}, {"daa", "", I64},
    ALU("sub"), {"@prefix"}, {"das", "", I64},
    ALU("xor"), {"@prefix"}, {"aaa", "", I64},
    ALU("cmp"), {"@prefix"}, {"aas", "", I64},
    X8(Entry({"inc", "Zv", I64})), X8(Entry({"dec", "Zv", I64})),
    X8(Entry({"push", "Zv", D64})), X8(Entry({"pop", "Zv", D64})),
    {"pusha/pushad", "", I64}, {"popa/popad", "", I64}, {"bound", "Gv,Ma", I64}, {"@63", "Ew,Gw"},
    {"@prefix"}, {"@prefix"}, {"@prefix"}, {"@prefix"},
    {"push", "Iz", D64}, {"imul", "Gv,Ev,Iz"}, {"push", "Ibs", D64}, {"imul", "Gv,Ev,Ibs"},
    {"insb"}, {"insw/insd"}, {"outsb"}, {"outsw/outsd"},
    X8(Entry({"@jcc", "Jb", F64})), X8(Entry({"@jcc", "Jb", F64})),
    {"#0", "Eb,Ib"}, {"#0", "Ev,Iz"}, {"#0", "Eb,Ib", I64}, {"#0", "Ev,Ibs"},
    {"test", "Eb,Gb"}, {"test", "Ev,Gv"}, {"xchg", "Eb,Gb"}, {"xchg", "Ev,Gv"},
    {"mov", "Eb,Gb"}, {"mov", "Ev,Gv"}, {"mov", "Gb,Eb"}, {"mov", "Gv,Ev"},
    {"mov", "Mw,Sw|Rv,Sw"}, {"lea", "Gv,M"}, {"mov", "Sw,Ew"}, {"#1", "", D64},
    {"@90"}, {"xchg", "Zv,rAX"}, {"xchg", "Zv,rAX"}, {"xchg", "Zv,rAX"},
    {"xchg", "Zv,rAX"}, {"xchg", "Zv,rAX"}, {"xchg", "Zv,rAX"}, {"xchg", "Zv,rAX"},
    {"cbw/cwde/cdqe"}, {"cwd/cdq/cqo"}, {"call", "Ap", I64}, {"fwait"},
    {"pushf/pushfd/pushfq", "", D64}, {"popf/popfd/popfq", "", D64}, {"sahf"}, {"lahf"},
    {"mov", "AL,Ob"}, {"mov", "rAX,Ov"}, {"mov", "Ob,AL"}, {"mov", "Ov,rAX"},
    {"movsb"}, {"movsw/movsd/movsq"}, {"cmpsb"}, {"cmpsw/cmpsd/cmpsq"},
    {"test", "AL,Ib"}, {"test", "rAX,Iz"}, {"stosb"}, {"stosw/stosd/stosq"},
    {"lodsb"}, {"lodsw/lodsd/lodsq"}, {"scasb"}, {"scasw/scasd/scasq"},
    X8(Entry({"mov", "Zb,Ib"})), X8(Entry({"mov", "Zv,Iv"})),
    {"#2", "Eb,Ib"}, {"#2", "Ev,Ib"}, {"ret", "Iw", F64}, {"ret", "", F64},
    {"les", "Gz,Mp", I64}, {"lds", "Gz,Mp", I64}, {"#11", "Eb,Ib"}, {"#12", "Ev,Iz"},
    {"enter", "Iw,Ib", D64}, {"leave", "", D64}, {"retf", "Iw"}, {"retf"},
    {"int3"}, {"int", "Ib"}, {"into", "", I64}, {"iret/iretd/iretq"},
    {"#2", "Eb,1"}, {"#2", "Ev,1"}, {"#2", "Eb,CL"}, {"#2", "Ev,CL"},
    {"aam", "Ib", I64}, {"aad", "Ib", I64}, {"salc", "", I64}, {"xlatb"},
    X8(Entry({"@x87"})),
    {"loopne", "Jb", F64}, {"loope", "Jb", F64}, {"loop", "Jb", F64}, {"@jcxz", "Jb", F64},
    {"in", "AL,Ib"}, {"in", "eAX,Ib"}, {"out", "Ib,AL"}, {"out", "Ib,eAX"},
    {"call", "Jz", F64}, {"jmp", "Jz", F64}, {"jmp", "Ap", I64}, {"jmp", "Jb", F64},
    {"in", "AL,DX"}, {"in", "eAX,DX"}, {"out", "DX,AL"}, {"out", "DX,eAX"},
    {"@prefix"}, {"int1"}, {"@prefix"}, {"@prefix"}, {"hlt"}, {"cmc"}, {"#3"}, {"#4"},
    {"clc"}, {"stc"}, {"cli"}, {"sti"}, {"cld"}, {"std"}, {"#5"}, {"#6"},
};
static_assert(std::size(kOne) == 256);

const Entry kTwo[] = {
    // 00
    {"#7"}, {"#8"}, {"lar", "Gv,Ew"}, {"lsl", "Gv,Ew"}, {}, {"syscall"}, {"clts"}, {"sysret"},
    {"invd"}, {"wbinvd"}, {}, {"ud2"}, {}, {"#15"}, {"femms"}, {},
    // 10
    X8(Entry({"@sse"})),
    {"#13"}, {"nop", "Ev"}, {"nop", "Ev"}, {"nop", "Ev"}, {"nop", "Ev"}, {"nop", "Ev"}, {"@1e"}, {"nop", "Ev"},
    // 20
    {"mov", "Rr,Cd"}, {"mov", "Rr,Dd"}, {"mov", "Cd,Rr"}, {"mov", "Dd,Rr"}, {}, {}, {}, {},
    X8(Entry({"@sse"})),
    // 30
    {"wrmsr"}, {"rdtsc"}, {"rdmsr"}, {"rdpmc"}, {"sysenter"}, {"sysexit"}, {}, {"getsec"},
    {"@0f38"}, {}, {"@0f3a"}, {}, {}, {}, {}, {},
    // 40
    X8(Entry({"@cmovcc", "Gv,Ev"})), X8(Entry({"@cmovcc", "Gv,Ev"})),
    // 50
    X8(Entry({"@sse"})), X8(Entry({"@sse"})),
    // 60
    X8(Entry({"@sse"})), X8(Entry({"@sse"})),
    // 70
    {"@sse"}, {"@shift"}, {"@shift"}, {"@shift"}, {"@sse"}, {"@sse"}, {"@sse"}, {"@77"},
    {}, {}, {}, {}, {"@sse"}, {"@sse"}, {"@sse"}, {"@sse"},
    // 80
    X8(Entry({"@jcc", "Jz", F64})), X8(Entry({"@jcc", "Jz", F64})),
    // 90
    X8(Entry({"@setcc", "Eb"})), X8(Entry({"@setcc", "Eb"})),
    // A0
    {"push", "FS", D64}, {"pop", "FS", D64}, {"cpuid"}, {"bt", "Ev,Gv"},
    {"shld", "Ev,Gv,Ib"}, {"shld", "Ev,Gv,CL"}, {}, {},
    {"push", "GS", D64}, {"pop", "GS", D64}, {"rsm"}, {"bts", "Ev,Gv"},
    {"shrd", "Ev,Gv,Ib"}, {"shrd", "Ev,Gv,CL"}, {"#14"}, {"imul", "Gv,Ev"},
    // B0
    {"cmpxchg", "Eb,Gb"}, {"cmpxchg", "Ev,Gv"}, {"lss", "Gv,Mp"}, {"btr", "Ev,Gv"},
    {"lfs", "Gv,Mp"}, {"lgs", "Gv,Mp"}, {"movzx", "Gv,Eb"}, {"movzx", "Gv,Ew"},
    {"^popcnt", "Gv,Ev"}, {"ud1", "Gv,Ev"}, {"#9", "Ev,Ib"}, {"btc", "Ev,Gv"},
    {"bsf^tzcnt", "Gv,Ev"}, {"bsr^lzcnt", "Gv,Ev"}, {"movsx", "Gv,Eb"}, {"movsx", "Gv,Ew"},
    // C0
    {"xadd", "Eb,Gb"}, {"xadd", "Ev,Gv"}, {"@sse"}, {"@sse"}, {"@sse"}, {"@sse"}, {"@sse"}, {"#10"},
    X8(Entry({"bswap", "Zv"})),
    // D0
    X8(Entry({"@sse"})), X8(Entry({"@sse"})),
    // E0
    X8(Entry({"@sse"})), X8(Entry({"@sse"})),
    // F0
    X8(Entry({"@sse"})), X4(Entry({"@sse"})), {"@sse"}, {"@sse"}, {"@sse"}, {"ud0", "Gv,Ev"},
};
static_assert(std::size(kTwo) == 256);

// Groups by ModRM.reg; an entry without operands takes those of the opcode.
const Entry kGroups[16][8] = {
    /* 0: 80-83 */ {{"add"}, {"or"}, {"adc"}, {"sbb"}, {"and"}, {"sub"}, {"xor"}, {"cmp"}},
    /* 1: 8F */ {{"pop", "Ev", D64}},
    /* 2: shifts */ {{"rol"}, {"ror"}, {"rcl"}, {"rcr"}, {"shl"}, {"shr"}, {"sal"}, {"sar"}},
    /* 3: F6 */ {{"test", "Eb,Ib"}, {"test", "Eb,Ib"}, {"not", "Eb"}, {"neg", "Eb"},
                 {"mul", "Eb"}, {"imul", "Eb"}, {"div", "Eb"}, {"idiv", "Eb"}},
    /* 4: F7 */ {{"test", "Ev,Iz"}, {"test", "Ev,Iz"}, {"not", "Ev"}, {"neg", "Ev"},
                 {"mul", "Ev"}, {"imul", "Ev"}, {"div", "Ev"}, {"idiv", "Ev"}},
    /* 5: FE */ {{"inc", "Eb"}, {"dec", "Eb"}},
    /* 6: FF */ {{"inc", "Ev"}, {"dec", "Ev"}, {"call", "Ev", F64}, {"call", "Mp"},
                 {"jmp", "Ev", F64}, {"jmp", "Mp"}, {"push", "Ev", D64}, {}},
    /* 7: 0F 00 */ {{"sldt", "Mw|Rv"}, {"str", "Mw|Rv"}, {"lldt", "Ew"}, {"ltr", "Ew"}, {"verr", "Ew"}, {"verw", "Ew"}},
    /* 8: 0F 01 */ {{"sgdt", "M"}, {"sidt", "M"}, {"lgdt", "M"}, {"lidt", "M"},
                    {"smsw", "Mw|Rv"}, {}, {"lmsw", "Ew"}, {"invlpg", "Mb"}},
    /* 9: 0F BA */ {{}, {}, {}, {}, {"bt"}, {"bts"}, {"btr"}, {"btc"}},
    /* 10: 0F C7 (in code) */ {},
    /* 11: C6 */ {{"mov", "Eb,Ib"}, {}, {}, {}, {}, {}, {}, {"|xabort", "|Ib"}},
    /* 12: C7 */ {{"mov", "Ev,Iz"}, {}, {}, {}, {}, {}, {}, {"|xbegin", "|Jz"}},
    /* 13: 0F 18 */ {{"prefetchnta|nop", "Mb|Ev"}, {"prefetcht0|nop", "Mb|Ev"}, {"prefetcht1|nop", "Mb|Ev"},
                     {"prefetcht2|nop", "Mb|Ev"}, {"nop", "Ev"}, {"nop", "Ev"}, {"nop", "Ev"}, {"nop", "Ev"}},
    /* 14: 0F AE (in code) */ {},
    /* 15: 0F 0D */ {{"prefetch", "Mb"}, {"prefetchw", "Mb"}, {"prefetchwt1", "Mb"}, {"prefetch", "Mb"},
                     {"prefetch", "Mb"}, {"prefetch", "Mb"}, {"prefetch", "Mb"}, {"prefetch", "Mb"}},
};

// The SSE maps: one entry per mandatory prefix (none, 66, F3, F2). Operands in their VEX form.
struct Row
{
    int op;
    Entry e[4];
};

#define MMX(o, n) {o, {{n, "Pq,Qq", NoVex}, {n, "Vx,Hx,Wx"}}}
#define MMXS(o, n) {o, {{n, "Pq,Qq", NoVex}, {n, "Vx,Hx,Wo"}}}
#define MMX2(o, n) {o, {{n, "Pq,Qq", NoVex}, {n, "Vx,Wx"}}}
#define P66(o, n, ops) {o, {{}, {n, ops}}}
#define V66(o, n, ops) {o, {{}, {n, ops, VexOnly}}}
#define PS4(o, n) {o, {{n "ps", "Vx,Hx,Wx"}, {n "pd", "Vx,Hx,Wx"}, {n "ss", "Vo,Ho,Wd"}, {n "sd", "Vo,Ho,Wq"}}}
#define PS2(o, n) {o, {{n "ps", "Vx,Hx,Wx"}, {n "pd", "Vx,Hx,Wx"}}}

const Row kMap1[] = {
    {0x10, {{"movups", "Vx,Wx"}, {"movupd", "Vx,Wx"}, {"movss", "Vo,Ho,Wd"}, {"movsd", "Vo,Ho,Wq"}}},
    {0x11, {{"movups", "Wx,Vx"}, {"movupd", "Wx,Vx"}, {"movss", "Wd,Ho,Vo"}, {"movsd", "Wq,Ho,Vo"}}},
    {0x12, {{"movlps|movhlps", "Vo,Ho,Mq|Vo,Ho,Uo"}, {"movlpd", "Vo,Ho,Mq"}, {"movsldup", "Vx,Wx"}, {"movddup", "Vx,Wq"}}},
    {0x13, {{"movlps", "Mq,Vo"}, {"movlpd", "Mq,Vo"}}},
    PS2(0x14, "unpckl"), PS2(0x15, "unpckh"),
    {0x16, {{"movhps|movlhps", "Vo,Ho,Mq|Vo,Ho,Uo"}, {"movhpd", "Vo,Ho,Mq"}, {"movshdup", "Vx,Wx"}}},
    {0x17, {{"movhps", "Mq,Vo"}, {"movhpd", "Mq,Vo"}}},
    {0x28, {{"movaps", "Vx,Wx"}, {"movapd", "Vx,Wx"}}},
    {0x29, {{"movaps", "Wx,Vx"}, {"movapd", "Wx,Vx"}}},
    {0x2A, {{"cvtpi2ps", "Vo,Qq", NoVex}, {"cvtpi2pd", "Vo,Qq", NoVex}, {"cvtsi2ss", "Vo,Ho,Ey"}, {"cvtsi2sd", "Vo,Ho,Ey"}}},
    {0x2B, {{"movntps", "Mx,Vx"}, {"movntpd", "Mx,Vx"}}},
    {0x2C, {{"cvttps2pi", "Pq,Wq", NoVex}, {"cvttpd2pi", "Pq,Wo", NoVex}, {"cvttss2si", "Gy,Wd"}, {"cvttsd2si", "Gy,Wq"}}},
    {0x2D, {{"cvtps2pi", "Pq,Wq", NoVex}, {"cvtpd2pi", "Pq,Wo", NoVex}, {"cvtss2si", "Gy,Wd"}, {"cvtsd2si", "Gy,Wq"}}},
    {0x2E, {{"ucomiss", "Vo,Wd"}, {"ucomisd", "Vo,Wq"}}},
    {0x2F, {{"comiss", "Vo,Wd"}, {"comisd", "Vo,Wq"}}},
    {0x50, {{"movmskps", "Gd,Ux"}, {"movmskpd", "Gd,Ux"}}},
    {0x51, {{"sqrtps", "Vx,Wx"}, {"sqrtpd", "Vx,Wx"}, {"sqrtss", "Vo,Ho,Wd"}, {"sqrtsd", "Vo,Ho,Wq"}}},
    {0x52, {{"rsqrtps", "Vx,Wx"}, {}, {"rsqrtss", "Vo,Ho,Wd"}}},
    {0x53, {{"rcpps", "Vx,Wx"}, {}, {"rcpss", "Vo,Ho,Wd"}}},
    PS2(0x54, "and"), PS2(0x55, "andn"), PS2(0x56, "or"), PS2(0x57, "xor"),
    PS4(0x58, "add"), PS4(0x59, "mul"),
    {0x5A, {{"cvtps2pd", "Vx,Wh"}, {"cvtpd2ps", "Vo,Wx"}, {"cvtss2sd", "Vo,Ho,Wd"}, {"cvtsd2ss", "Vo,Ho,Wq"}}},
    {0x5B, {{"cvtdq2ps", "Vx,Wx"}, {"cvtps2dq", "Vx,Wx"}, {"cvttps2dq", "Vx,Wx"}}},
    PS4(0x5C, "sub"), PS4(0x5D, "min"), PS4(0x5E, "div"), PS4(0x5F, "max"),
    MMX(0x60, "punpcklbw"), MMX(0x61, "punpcklwd"), MMX(0x62, "punpckldq"), MMX(0x63, "packsswb"),
    MMX(0x64, "pcmpgtb"), MMX(0x65, "pcmpgtw"), MMX(0x66, "pcmpgtd"), MMX(0x67, "packuswb"),
    MMX(0x68, "punpckhbw"), MMX(0x69, "punpckhwd"), MMX(0x6A, "punpckhdq"), MMX(0x6B, "packssdw"),
    P66(0x6C, "punpcklqdq", "Vx,Hx,Wx"), P66(0x6D, "punpckhqdq", "Vx,Hx,Wx"),
    {0x6E, {{"movd/movq", "Pq,Ey", NoVex | ByW}, {"movd/movq", "Vo,Ey", ByW}}},
    {0x6F, {{"movq", "Pq,Qq", NoVex}, {"movdqa", "Vx,Wx"}, {"movdqu", "Vx,Wx"}, {"vmovdqu8/vmovdqu16", "Vx,Wx", EvexOnly | ByW}}},
    {0x70, {{"pshufw", "Pq,Qq,Ib", NoVex}, {"pshufd", "Vx,Wx,Ib"}, {"pshufhw", "Vx,Wx,Ib"}, {"pshuflw", "Vx,Wx,Ib"}}},
    MMX(0x74, "pcmpeqb"), MMX(0x75, "pcmpeqw"), MMX(0x76, "pcmpeqd"),
    {0x7C, {{}, {"haddpd", "Vx,Hx,Wx"}, {}, {"haddps", "Vx,Hx,Wx"}}},
    {0x7D, {{}, {"hsubpd", "Vx,Hx,Wx"}, {}, {"hsubps", "Vx,Hx,Wx"}}},
    {0x7E, {{"movd/movq", "Ey,Pq", NoVex | ByW}, {"movd/movq", "Ey,Vo", ByW}, {"movq", "Vo,Wq"}}},
    {0x7F, {{"movq", "Qq,Pq", NoVex}, {"movdqa", "Wx,Vx"}, {"movdqu", "Wx,Vx"}, {"vmovdqu8/vmovdqu16", "Wx,Vx", EvexOnly | ByW}}},
    {0xC2, {{"cmpps", "Vx,Hx,Wx,Ib", Predicate}, {"cmppd", "Vx,Hx,Wx,Ib", Predicate},
            {"cmpss", "Vo,Ho,Wd,Ib", Predicate}, {"cmpsd", "Vo,Ho,Wq,Ib", Predicate}}},
    {0xC3, {{"movnti", "My,Gy", NoVex}}},
    {0xC4, {{"pinsrw", "Pq,Mw,Ib|Pq,Rd,Ib", NoVex}, {"pinsrw", "Vo,Ho,Mw,Ib|Vo,Ho,Rd,Ib"}}},
    {0xC5, {{"pextrw", "Gd,Nq,Ib", NoVex}, {"pextrw", "Gd,Uo,Ib"}}},
    {0xC6, {{"shufps", "Vx,Hx,Wx,Ib"}, {"shufpd", "Vx,Hx,Wx,Ib"}}},
    {0xD0, {{}, {"addsubpd", "Vx,Hx,Wx"}, {}, {"addsubps", "Vx,Hx,Wx"}}},
    MMXS(0xD1, "psrlw"), MMXS(0xD2, "psrld"), MMXS(0xD3, "psrlq"), MMX(0xD4, "paddq"), MMX(0xD5, "pmullw"),
    {0xD6, {{}, {"movq", "Wq,Vo"}, {"movq2dq", "Vo,Nq", NoVex}, {"movdq2q", "Pq,Uo", NoVex}}},
    {0xD7, {{"pmovmskb", "Gd,Nq", NoVex}, {"pmovmskb", "Gd,Ux"}}},
    MMX(0xD8, "psubusb"), MMX(0xD9, "psubusw"), MMX(0xDA, "pminub"), MMX(0xDB, "pand"),
    MMX(0xDC, "paddusb"), MMX(0xDD, "paddusw"), MMX(0xDE, "pmaxub"), MMX(0xDF, "pandn"),
    MMX(0xE0, "pavgb"), MMXS(0xE1, "psraw"), MMXS(0xE2, "psrad"), MMX(0xE3, "pavgw"),
    MMX(0xE4, "pmulhuw"), MMX(0xE5, "pmulhw"),
    {0xE6, {{}, {"cvttpd2dq", "Vo,Wx"}, {"cvtdq2pd", "Vx,Wh"}, {"cvtpd2dq", "Vo,Wx"}}},
    {0xE7, {{"movntq", "Mq,Pq", NoVex}, {"movntdq", "Mx,Vx"}}},
    MMX(0xE8, "psubsb"), MMX(0xE9, "psubsw"), MMX(0xEA, "pminsw"), MMX(0xEB, "por"),
    MMX(0xEC, "paddsb"), MMX(0xED, "paddsw"), MMX(0xEE, "pmaxsw"), MMX(0xEF, "pxor"),
    {0xF0, {{}, {}, {}, {"lddqu", "Vx,Mx"}}},
    MMXS(0xF1, "psllw"), MMXS(0xF2, "pslld"), MMXS(0xF3, "psllq"), MMX(0xF4, "pmuludq"),
    MMX(0xF5, "pmaddwd"), MMX(0xF6, "psadbw"),
    {0xF7, {{"maskmovq", "Pq,Nq", NoVex}, {"maskmovdqu", "Vo,Uo"}}},
    MMX(0xF8, "psubb"), MMX(0xF9, "psubw"), MMX(0xFA, "psubd"), MMX(0xFB, "psubq"),
    MMX(0xFC, "paddb"), MMX(0xFD, "paddw"), MMX(0xFE, "paddd"),
};

const Row kMap2[] = {
    MMX(0x00, "pshufb"), MMX(0x01, "phaddw"), MMX(0x02, "phaddd"), MMX(0x03, "phaddsw"),
    MMX(0x04, "pmaddubsw"), MMX(0x05, "phsubw"), MMX(0x06, "phsubd"), MMX(0x07, "phsubsw"),
    MMX(0x08, "psignb"), MMX(0x09, "psignw"), MMX(0x0A, "psignd"), MMX(0x0B, "pmulhrsw"),
    V66(0x0C, "vpermilps", "Vx,Hx,Wx"), V66(0x0D, "vpermilpd", "Vx,Hx,Wx"),
    V66(0x0E, "vtestps", "Vx,Wx"), V66(0x0F, "vtestpd", "Vx,Wx"),
    {0x10, {{}, {"pblendvb", "Vo,Wo,X0", NoVex}}},
    V66(0x13, "vcvtph2ps", "Vx,Wh"),
    {0x14, {{}, {"blendvps", "Vo,Wo,X0", NoVex}}},
    {0x15, {{}, {"blendvpd", "Vo,Wo,X0", NoVex}}},
    V66(0x16, "vpermps", "Vx,Hx,Wx"),
    P66(0x17, "ptest", "Vx,Wx"),
    V66(0x18, "vbroadcastss", "Vx,Wd"), V66(0x19, "vbroadcastsd", "Vx,Wq"), V66(0x1A, "vbroadcastf128", "Vx,Mo"),
    MMX2(0x1C, "pabsb"), MMX2(0x1D, "pabsw"), MMX2(0x1E, "pabsd"),
    P66(0x20, "pmovsxbw", "Vx,Wh"), P66(0x21, "pmovsxbd", "Vx,Wr"), P66(0x22, "pmovsxbq", "Vx,We"),
    P66(0x23, "pmovsxwd", "Vx,Wh"), P66(0x24, "pmovsxwq", "Vx,Wr"), P66(0x25, "pmovsxdq", "Vx,Wh"),
    {0x26, {{}, {"vptestmb/vptestmw", "Kr,Hx,Wx", EvexOnly | ByW}, {"vptestnmb/vptestnmw", "Kr,Hx,Wx", EvexOnly | ByW}}},
    {0x27, {{}, {"vptestmd/vptestmq", "Kr,Hx,Wx", EvexOnly | ByW}, {"vptestnmd/vptestnmq", "Kr,Hx,Wx", EvexOnly | ByW}}},
    P66(0x28, "pmuldq", "Vx,Hx,Wx"), P66(0x29, "pcmpeqq", "Vx,Hx,Wx"), P66(0x2A, "movntdqa", "Vx,Mx"),
    P66(0x2B, "packusdw", "Vx,Hx,Wx"),
    V66(0x2C, "vmaskmovps", "Vx,Hx,Mx"), V66(0x2D, "vmaskmovpd", "Vx,Hx,Mx"),
    V66(0x2E, "vmaskmovps", "Mx,Hx,Vx"), V66(0x2F, "vmaskmovpd", "Mx,Hx,Vx"),
    P66(0x30, "pmovzxbw", "Vx,Wh"), P66(0x31, "pmovzxbd", "Vx,Wr"), P66(0x32, "pmovzxbq", "Vx,We"),
    P66(0x33, "pmovzxwd", "Vx,Wh"), P66(0x34, "pmovzxwq", "Vx,Wr"), P66(0x35, "pmovzxdq", "Vx,Wh"),
    V66(0x36, "vpermd", "Vx,Hx,Wx"), P66(0x37, "pcmpgtq", "Vx,Hx,Wx"),
    P66(0x38, "pminsb", "Vx,Hx,Wx"), P66(0x39, "pminsd", "Vx,Hx,Wx"), P66(0x3A, "pminuw", "Vx,Hx,Wx"),
    P66(0x3B, "pminud", "Vx,Hx,Wx"), P66(0x3C, "pmaxsb", "Vx,Hx,Wx"), P66(0x3D, "pmaxsd", "Vx,Hx,Wx"),
    P66(0x3E, "pmaxuw", "Vx,Hx,Wx"), P66(0x3F, "pmaxud", "Vx,Hx,Wx"),
    P66(0x40, "pmulld", "Vx,Hx,Wx"), P66(0x41, "phminposuw", "Vo,Wo"),
    {0x45, {{}, {"vpsrlvd/vpsrlvq", "Vx,Hx,Wx", VexOnly | ByW}}},
    V66(0x46, "vpsravd", "Vx,Hx,Wx"),
    {0x47, {{}, {"vpsllvd/vpsllvq", "Vx,Hx,Wx", VexOnly | ByW}}},
    V66(0x58, "vpbroadcastd", "Vx,Wd"), V66(0x59, "vpbroadcastq", "Vx,Wq"), V66(0x5A, "vbroadcasti128", "Vx,Mo"),
    {0x64, {{}, {"vpblendmd/vpblendmq", "Vx,Hx,Wx", EvexOnly | ByW}}},
    {0x65, {{}, {"vblendmps/vblendmpd", "Vx,Hx,Wx", EvexOnly | ByW}}},
    {0x66, {{}, {"vpblendmb/vpblendmw", "Vx,Hx,Wx", EvexOnly | ByW}}},
    {0x75, {{}, {"vpermi2b/vpermi2w", "Vx,Hx,Wx", EvexOnly | ByW}}},
    {0x76, {{}, {"vpermi2d/vpermi2q", "Vx,Hx,Wx", EvexOnly | ByW}}},
    {0x77, {{}, {"vpermi2ps/vpermi2pd", "Vx,Hx,Wx", EvexOnly | ByW}}},
    V66(0x78, "vpbroadcastb", "Vx,Wb"), V66(0x79, "vpbroadcastw", "Vx,Ww"),
    {0x7A, {{}, {"vpbroadcastb", "Vx,Rd", EvexOnly}}},
    {0x7B, {{}, {"vpbroadcastw", "Vx,Rd", EvexOnly}}},
    {0x7C, {{}, {"vpbroadcastd/vpbroadcastq", "Vx,Ry", EvexOnly | ByW}}},
    {0x7D, {{}, {"vpermt2b/vpermt2w", "Vx,Hx,Wx", EvexOnly | ByW}}},
    {0x7E, {{}, {"vpermt2d/vpermt2q", "Vx,Hx,Wx", EvexOnly | ByW}}},
    {0x7F, {{}, {"vpermt2ps/vpermt2pd", "Vx,Hx,Wx", EvexOnly | ByW}}},
    {0x88, {{}, {"vexpandps/vexpandpd", "Vx,Wx", EvexOnly | ByW}}},
    {0x89, {{}, {"vpexpandd/vpexpandq", "Vx,Wx", EvexOnly | ByW}}},
    {0x8A, {{}, {"vcompressps/vcompresspd", "Wx,Vx", EvexOnly | ByW}}},
    {0x8B, {{}, {"vpcompressd/vpcompressq", "Wx,Vx", EvexOnly | ByW}}},
    {0x8D, {{}, {"vpermb/vpermw", "Vx,Hx,Wx", EvexOnly | ByW}}},
    {0x8C, {{}, {"vpmaskmovd/vpmaskmovq", "Vx,Hx,Mx", VexOnly | ByW}}},
    {0x8E, {{}, {"vpmaskmovd/vpmaskmovq", "Mx,Hx,Vx", VexOnly | ByW}}},
    {0xC8, {{"sha1nexte", "Vo,Wo", NoVex}}}, {0xC9, {{"sha1msg1", "Vo,Wo", NoVex}}},
    {0xCA, {{"sha1msg2", "Vo,Wo", NoVex}}}, {0xCB, {{"sha256rnds2", "Vo,Wo,X0", NoVex}}},
    {0xCC, {{"sha256msg1", "Vo,Wo", NoVex}}}, {0xCD, {{"sha256msg2", "Vo,Wo", NoVex}}},
    P66(0xDB, "aesimc", "Vo,Wo"), P66(0xDC, "aesenc", "Vx,Hx,Wx"), P66(0xDD, "aesenclast", "Vx,Hx,Wx"),
    P66(0xDE, "aesdec", "Vx,Hx,Wx"), P66(0xDF, "aesdeclast", "Vx,Hx,Wx"),
    {0xF2, {{"andn", "Gy,By,Ey", VexOnly}}},
    {0xF3, {{"@blsr"}}},
    {0xF5, {{"bzhi", "Gy,Ey,By", VexOnly}, {}, {"pext", "Gy,By,Ey", VexOnly}, {"pdep", "Gy,By,Ey", VexOnly}}},
    {0xF6, {{}, {"adcx", "Gy,Ey", NoVex}, {"adox", "Gy,Ey", NoVex}, {"mulx", "Gy,By,Ey", VexOnly}}},
    {0xF7, {{"bextr", "Gy,Ey,By", VexOnly}, {"shlx", "Gy,Ey,By", VexOnly}, {"sarx", "Gy,Ey,By", VexOnly},
            {"shrx", "Gy,Ey,By", VexOnly}}},
};

const Row kMap3[] = {
    V66(0x00, "vpermq", "Vx,Wx,Ib"), V66(0x01, "vpermpd", "Vx,Wx,Ib"), V66(0x02, "vpblendd", "Vx,Hx,Wx,Ib"),
    V66(0x04, "vpermilps", "Vx,Wx,Ib"), V66(0x05, "vpermilpd", "Vx,Wx,Ib"), V66(0x06, "vperm2f128", "Vx,Hx,Wx,Ib"),
    P66(0x08, "roundps", "Vx,Wx,Ib"), P66(0x09, "roundpd", "Vx,Wx,Ib"),
    P66(0x0A, "roundss", "Vo,Ho,Wd,Ib"), P66(0x0B, "roundsd", "Vo,Ho,Wq,Ib"),
    P66(0x0C, "blendps", "Vx,Hx,Wx,Ib"), P66(0x0D, "blendpd", "Vx,Hx,Wx,Ib"), P66(0x0E, "pblendw", "Vx,Hx,Wx,Ib"),
    {0x0F, {{"palignr", "Pq,Qq,Ib", NoVex}, {"palignr", "Vx,Hx,Wx,Ib"}}},
    P66(0x14, "pextrb", "Mb,Vo,Ib|Rd,Vo,Ib"), P66(0x15, "pextrw", "Mw,Vo,Ib|Rd,Vo,Ib"),
    {0x16, {{}, {"pextrd/pextrq", "Ey,Vo,Ib", ByW}}},
    P66(0x17, "extractps", "Md,Vo,Ib|Rd,Vo,Ib"),
    {0x1E, {{}, {"vpcmpud/vpcmpuq", "Kr,Hx,Wx,Ib", EvexOnly | ByW | Predicate}}},
    {0x1F, {{}, {"vpcmpd/vpcmpq", "Kr,Hx,Wx,Ib", EvexOnly | ByW | Predicate}}},
    {0x25, {{}, {"vpternlogd/vpternlogq", "Vx,Hx,Wx,Ib", EvexOnly | ByW}}},
    {0x3E, {{}, {"vpcmpub/vpcmpuw", "Kr,Hx,Wx,Ib", EvexOnly | ByW | Predicate}}},
    {0x3F, {{}, {"vpcmpb/vpcmpw", "Kr,Hx,Wx,Ib", EvexOnly | ByW | Predicate}}},
    V66(0x18, "vinsertf128", "Vx,Hx,Wo,Ib"), V66(0x19, "vextractf128", "Wo,Vx,Ib"), V66(0x1D, "vcvtps2ph", "Wh,Vx,Ib"),
    P66(0x20, "pinsrb", "Vo,Ho,Mb,Ib|Vo,Ho,Rd,Ib"), P66(0x21, "insertps", "Vo,Ho,Wd,Ib"),
    {0x22, {{}, {"pinsrd/pinsrq", "Vo,Ho,Ey,Ib", ByW}}},
    {0x1A, {{}, {"vinsertf32x8/vinsertf64x4", "Vx,Hx,Wh,Ib", EvexOnly | ByW}}},
    {0x1B, {{}, {"vextractf32x8/vextractf64x4", "Wh,Vx,Ib", EvexOnly | ByW}}},
    {0x3A, {{}, {"vinserti32x8/vinserti64x4", "Vx,Hx,Wh,Ib", EvexOnly | ByW}}},
    {0x3B, {{}, {"vextracti32x8/vextracti64x4", "Wh,Vx,Ib", EvexOnly | ByW}}},
    V66(0x38, "vinserti128", "Vx,Hx,Wo,Ib"), V66(0x39, "vextracti128", "Wo,Vx,Ib"),
    P66(0x40, "dpps", "Vx,Hx,Wx,Ib"), P66(0x41, "dppd", "Vo,Ho,Wo,Ib"), P66(0x42, "mpsadbw", "Vx,Hx,Wx,Ib"),
    P66(0x44, "pclmulqdq", "Vo,Ho,Wo,Ib"), V66(0x46, "vperm2i128", "Vx,Hx,Wx,Ib"),
    V66(0x4A, "vblendvps", "Vx,Hx,Wx,Lx"), V66(0x4B, "vblendvpd", "Vx,Hx,Wx,Lx"), V66(0x4C, "vpblendvb", "Vx,Hx,Wx,Lx"),
    P66(0x60, "pcmpestrm", "Vo,Wo,Ib"), P66(0x61, "pcmpestri", "Vo,Wo,Ib"),
    P66(0x62, "pcmpistrm", "Vo,Wo,Ib"), P66(0x63, "pcmpistri", "Vo,Wo,Ib"),
    {0xCC, {{"sha1rnds4", "Vo,Wo,Ib", NoVex}}},
    P66(0xDF, "aeskeygenassist", "Vo,Wo,Ib"),
    {0xF0, {{}, {}, {}, {"rorx", "Gy,Ey,Ib", VexOnly}}},
};

template<size_t N>
std::array<const Row *, 256> rowIndex(const Row (&rows)[N])
{
    std::array<const Row *, 256> index{};
    for (const Row &row : rows)
        index[size_t(row.op)] = &row;
    return index;
}

const Row *sseRow(int map, int op)
{
    static const auto one = rowIndex(kMap1);
    static const auto two = rowIndex(kMap2);
    static const auto three = rowIndex(kMap3);
    return (map == 1 ? one : map == 2 ? two : three)[size_t(op)];
}

// FMA (VEX 66 0F38 96-BF): vfmadd132ps and friends, generated.
QString fmaName(int op, bool w)
{
    const int kind = op & 0x0F;
    if ((op >> 4) < 9 || (op >> 4) > 0xB || kind < 6)
        return {};
    static const char *const kKinds[10] = {"fmaddsub", "fmsubadd", "fmadd", "fmadd", "fmsub", "fmsub",
                                           "fnmadd", "fnmadd", "fnmsub", "fnmsub"};
    static const char *const kOrder[3] = {"132", "213", "231"};
    const bool scalar = kind >= 8 && (kind & 1);
    return QStringLiteral("v%1%2%3").arg(QLatin1String(kKinds[kind - 6]), QLatin1String(kOrder[(op >> 4) - 9]),
                                         QLatin1String(scalar ? (w ? "sd" : "ss") : (w ? "pd" : "ps")));
}

const char *const kCc[16] = {"o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "p", "np", "l", "ge", "le", "g"};
const char *const kReg8Legacy[8] = {"al", "cl", "dl", "bl", "ah", "ch", "dh", "bh"};
const char *const kReg8[16] = {"al", "cl", "dl", "bl", "spl", "bpl", "sil", "dil",
                               "r8b", "r9b", "r10b", "r11b", "r12b", "r13b", "r14b", "r15b"};
const char *const kReg16[16] = {"ax", "cx", "dx", "bx", "sp", "bp", "si", "di",
                                "r8w", "r9w", "r10w", "r11w", "r12w", "r13w", "r14w", "r15w"};
const char *const kReg32[16] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi",
                                "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d"};
const char *const kReg64[16] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
                                "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"};
const char *const kSegments[6] = {"es", "cs", "ss", "ds", "fs", "gs"};

// x87 (D8-DF).
const char *const kX87Memory[8][8] = {
    {"fadd", "fmul", "fcom", "fcomp", "fsub", "fsubr", "fdiv", "fdivr"},
    {"fld", nullptr, "fst", "fstp", "fldenv", "fldcw", "fnstenv", "fnstcw"},
    {"fiadd", "fimul", "ficom", "ficomp", "fisub", "fisubr", "fidiv", "fidivr"},
    {"fild", "fisttp", "fist", "fistp", nullptr, "fld", nullptr, "fstp"},
    {"fadd", "fmul", "fcom", "fcomp", "fsub", "fsubr", "fdiv", "fdivr"},
    {"fld", "fisttp", "fst", "fstp", "frstor", nullptr, "fnsave", "fnstsw"},
    {"fiadd", "fimul", "ficom", "ficomp", "fisub", "fisubr", "fidiv", "fidivr"},
    {"fild", "fisttp", "fist", "fistp", "fbld", "fild", "fbstp", "fistp"},
};
const quint8 kX87MemorySize[8][8] = {
    {4, 4, 4, 4, 4, 4, 4, 4}, {4, 0, 4, 4, 0, 2, 0, 2}, {4, 4, 4, 4, 4, 4, 4, 4}, {4, 4, 4, 4, 0, 10, 0, 10},
    {8, 8, 8, 8, 8, 8, 8, 8}, {8, 8, 8, 8, 0, 0, 0, 2}, {2, 2, 2, 2, 2, 2, 2, 2}, {2, 2, 2, 2, 10, 8, 10, 8},
};
struct X87Register
{
    const char *name = nullptr;
    int form = 0; // 0 none, 1 "st, st(i)", 2 "st(i), st", 3 "st(i)"
};
const X87Register kX87Register[8][8] = {
    {{"fadd", 1}, {"fmul", 1}, {"fcom", 3}, {"fcomp", 3}, {"fsub", 1}, {"fsubr", 1}, {"fdiv", 1}, {"fdivr", 1}},
    {{"fld", 3}, {"fxch", 3}, {}, {"fstp", 3}},
    {{"fcmovb", 1}, {"fcmove", 1}, {"fcmovbe", 1}, {"fcmovu", 1}},
    {{"fcmovnb", 1}, {"fcmovne", 1}, {"fcmovnbe", 1}, {"fcmovnu", 1}, {}, {"fucomi", 1}, {"fcomi", 1}},
    {{"fadd", 2}, {"fmul", 2}, {"fcom", 3}, {"fcomp", 3}, {"fsubr", 2}, {"fsub", 2}, {"fdivr", 2}, {"fdiv", 2}},
    {{"ffree", 3}, {"fxch", 3}, {"fst", 3}, {"fstp", 3}, {"fucom", 3}, {"fucomp", 3}},
    {{"faddp", 2}, {"fmulp", 2}, {"fcomp", 3}, {}, {"fsubrp", 2}, {"fsubp", 2}, {"fdivrp", 2}, {"fdivp", 2}},
    {{"ffreep", 3}, {"fxch", 3}, {"fstp", 3}, {"fstp", 3}, {}, {"fucomip", 1}, {"fcomip", 1}},
};
const char *const kD9Rows[4][8] = {
    {"fchs", "fabs", nullptr, nullptr, "ftst", "fxam", nullptr, nullptr},
    {"fld1", "fldl2t", "fldl2e", "fldpi", "fldlg2", "fldln2", "fldz", nullptr},
    {"f2xm1", "fyl2x", "fptan", "fpatan", "fxtract", "fprem1", "fdecstp", "fincstp"},
    {"fprem", "fyl2xp1", "fsqrt", "fsincos", "frndint", "fscale", "fsin", "fcos"},
};

QString hex(quint64 value)
{
    return QStringLiteral("0x") + QString::number(value, 16);
}

quint64 mask(int bits)
{
    return bits >= 64 ? ~quint64(0) : (quint64(1) << bits) - 1;
}

QLatin1String sizeName(int bytes)
{
    switch (bytes) {
    case 1: return QLatin1String("byte ptr ");
    case 2: return QLatin1String("word ptr ");
    case 4: return QLatin1String("dword ptr ");
    case 6: return QLatin1String("fword ptr ");
    case 8: return QLatin1String("qword ptr ");
    case 10: return QLatin1String("tbyte ptr ");
    case 16: return QLatin1String("xmmword ptr ");
    case 32: return QLatin1String("ymmword ptr ");
    case 64: return QLatin1String("zmmword ptr ");
    }
    return QLatin1String("");
}

// "a|b": the memory or the register form.
std::string_view alternative(std::string_view text, bool reg)
{
    const size_t bar = text.find('|');
    if (bar == std::string_view::npos)
        return text;
    return reg ? text.substr(bar + 1) : text.substr(0, bar);
}

bool needsModrm(std::string_view ops)
{
    size_t start = 0;
    while (start <= ops.size()) {
        size_t end = ops.find_first_of(",|", start);
        if (end == std::string_view::npos)
            end = ops.size();
        const std::string_view t = ops.substr(start, end - start);
        if (!t.empty() && std::strchr("EGMRVWUPQNSCDK", t[0])
            && (t.size() == 1 || (t[1] >= 'a' && t[1] <= 'z')))
            return true;
        start = end + 1;
    }
    return false;
}

class Decoder
{
public:
    Decoder(const uchar *data, qint64 available, quint64 address, Mode mode, bool text)
        : m_data(data)
        , m_available(int(std::clamp<qint64>(available, 0, 15)))
        , m_address(address)
        , m_mode(int(mode))
        , m_text(text)
    {
    }

    Instruction run();

private:
    quint8 next()
    {
        if (m_pos >= m_available) {
            m_bad = true;
            return 0;
        }
        return m_data[m_pos++];
    }
    quint8 peek() const { return m_pos < m_available ? m_data[m_pos] : 0; }
    quint64 readUnsigned(int bytes)
    {
        quint64 value = 0;
        for (int i = 0; i < bytes; ++i)
            value |= quint64(next()) << (8 * i);
        return value;
    }
    qint64 readSigned(int bytes)
    {
        const quint64 value = readUnsigned(bytes);
        const int shift = 64 - 8 * bytes;
        return qint64(value << shift) >> shift;
    }

    bool w() const { return (m_rex & 8) || ((m_vex || m_evex) && m_vexW); }
    int extR() const { return (m_rex & 4) ? 8 : m_vexR; }
    int extX() const { return (m_rex & 2) ? 8 : m_vexX; }
    int extB() const { return (m_rex & 1) ? 8 : m_vexB; }

    void readModrm();
    bool parseVex(quint8 kind);
    bool parseEvex();
    Instruction unknownWithLength(int map, int op);
    Instruction invalid() const;
    bool resolve(int map, int op, Entry &entry, QString &name);
    bool x87(int op, QString &name, QStringList &operands);
    bool group9(QString &name, std::string_view &ops);
    bool group15(QString &name, std::string_view &ops);
    bool maskInstruction(int op, QString &name, Entry &entry);

    QString gpr(int n, int bits) const;
    QString vreg(int n, int bytes) const;
    QString memory(int bytes) const;
    int gprBits(char code) const;
    int memoryBytes(char code) const;
    int vectorRegBytes(char code) const;

    const uchar *m_data;
    int m_available;
    quint64 m_address;
    int m_mode;
    bool m_text;
    int m_pos = 0;
    bool m_bad = false;

    bool m_opsize = false, m_adsize = false, m_lock = false;
    int m_rep = 0;
    int m_segment = -1;
    int m_rex = 0;
    bool m_vex = false, m_evex = false, m_vexW = false;
    int m_vexR = 0, m_vexX = 0, m_vexB = 0, m_vexRR = 0, m_vexVV = 0, m_evexX = 0;
    int m_vvvv = 0, m_pp = 0, m_vexMap = 0, m_vecBytes = 16;
    int m_aaa = 0;
    bool m_zeroing = false, m_broadcast = false;

    bool m_hasModrm = false;
    int m_mod = 0, m_reg = 0, m_rm = 0;
    int m_base = -1, m_index = -1, m_scale = 1;
    qint64 m_disp = 0;
    bool m_rip = false;

    int m_osz = 32, m_asz = 32;
};

QString Decoder::gpr(int n, int bits) const
{
    switch (bits) {
    case 8: return QLatin1String((m_rex || m_vex || m_evex) ? kReg8[n & 15] : kReg8Legacy[n & 7]);
    case 16: return QLatin1String(kReg16[n & 15]);
    case 32: return QLatin1String(kReg32[n & 15]);
    }
    return QLatin1String(kReg64[n & 15]);
}

QString Decoder::vreg(int n, int bytes) const
{
    return QLatin1String(bytes >= 64 ? "zmm" : bytes == 32 ? "ymm" : "xmm") + QString::number(n);
}

int Decoder::gprBits(char code) const
{
    switch (code) {
    case 'b': return 8;
    case 'w': return 16;
    case 'd': return 32;
    case 'q': return 64;
    case 'y': return w() && m_mode == 64 ? 64 : 32;
    case 'z': return m_osz == 16 ? 16 : 32;
    case 'r': return m_mode == 64 ? 64 : 32;
    }
    return m_osz; // 'v'
}

int Decoder::memoryBytes(char code) const
{
    switch (code) {
    case 'b': return 1;
    case 'w': return 2;
    case 'd': return 4;
    case 'q': return 8;
    case 't': return 10;
    case 'o': return 16;
    case 'x': return m_vecBytes;
    case 'h': return m_vecBytes / 2;
    case 'r': return m_vecBytes / 4;
    case 'e': return m_vecBytes / 8;
    case 'v': return m_osz / 8;
    case 'y': return w() && m_mode == 64 ? 8 : 4;
    case 'z': return m_osz == 16 ? 2 : 4;
    case 'p': return m_osz == 16 ? 4 : m_osz == 32 ? 6 : 10;
    case 'a': return m_osz == 16 ? 4 : 8;
    }
    return 0;
}

int Decoder::vectorRegBytes(char code) const
{
    switch (code) {
    case 'x': return m_vecBytes;
    case 'h': return std::max(16, m_vecBytes / 2);
    }
    return 16;
}

QString Decoder::memory(int bytes) const
{
    QString text = sizeName(bytes);
    if (m_segment >= 0)
        text += QLatin1String(kSegments[m_segment]) + QLatin1Char(':');
    text += QLatin1Char('[');
    const char *const *regs = m_asz == 64 ? kReg64 : m_asz == 32 ? kReg32 : kReg16;
    bool any = false;
    if (m_rip) {
        text += QLatin1String(m_asz == 64 ? "rip" : "eip");
        any = true;
    }
    if (m_base >= 0) {
        text += QLatin1String(regs[m_base]);
        any = true;
    }
    if (m_index >= 0) {
        if (any)
            text += QLatin1Char('+');
        text += QLatin1String(regs[m_index]);
        if (m_scale > 1)
            text += QLatin1Char('*') + QString::number(m_scale);
        any = true;
    }
    if (!any)
        text += hex(quint64(m_disp) & mask(m_asz));
    else if (m_disp > 0)
        text += QLatin1Char('+') + hex(quint64(m_disp));
    else if (m_disp < 0)
        text += QLatin1Char('-') + hex(quint64(-m_disp));
    return text + QLatin1Char(']');
}

void Decoder::readModrm()
{
    if (m_hasModrm)
        return;
    const quint8 b = next();
    m_hasModrm = true;
    m_mod = b >> 6;
    m_reg = (b >> 3) & 7;
    m_rm = b & 7;
    if (m_mod == 3)
        return;
    if (m_asz == 16) {
        static const int kBase[8] = {3, 3, 5, 5, 6, 7, 5, 3};
        static const int kIndex[8] = {6, 7, 6, 7, -1, -1, -1, -1};
        m_base = kBase[m_rm];
        m_index = kIndex[m_rm];
        if (m_mod == 0 && m_rm == 6) {
            m_base = -1;
            m_disp = qint64(readUnsigned(2));
        } else if (m_mod == 1) {
            m_disp = readSigned(1);
        } else if (m_mod == 2) {
            m_disp = readSigned(2);
        }
        return;
    }
    bool noBase = false;
    if (m_rm == 4) {
        const quint8 sib = next();
        m_scale = 1 << (sib >> 6);
        const int index = ((sib >> 3) & 7) | extX();
        m_index = index == 4 ? -1 : index;
        if ((sib & 7) == 5 && m_mod == 0)
            noBase = true;
        else
            m_base = (sib & 7) | extB();
    } else if (m_rm == 5 && m_mod == 0) {
        noBase = true;
        m_rip = m_mode == 64;
    } else {
        m_base = m_rm | extB();
    }
    if (m_mod == 1) {
        m_disp = readSigned(1);
        if (m_evex) // compressed displacement: a multiple of the memory operand
            m_disp *= m_broadcast ? (m_vexW ? 8 : 4) : m_vecBytes;
    } else if (m_mod == 2 || noBase) {
        m_disp = readSigned(4);
    }
}

bool Decoder::parseVex(quint8 kind)
{
    if (m_rex || m_opsize || m_rep || m_lock)
        return false;
    m_vex = true;
    const quint8 b1 = next();
    m_vexR = (b1 & 0x80) ? 0 : 8;
    if (kind == 0xC5) {
        m_vexMap = 1;
        m_vvvv = (~b1 >> 3) & 15;
        m_vecBytes = (b1 & 4) ? 32 : 16;
        m_pp = b1 & 3;
    } else {
        m_vexX = (b1 & 0x40) ? 0 : 8;
        m_vexB = (b1 & 0x20) ? 0 : 8;
        m_vexMap = b1 & 0x1F;
        const quint8 b2 = next();
        m_vexW = b2 & 0x80;
        m_vvvv = (~b2 >> 3) & 15;
        m_vecBytes = (b2 & 4) ? 32 : 16;
        m_pp = b2 & 3;
    }
    if (m_mode != 64) {
        m_vexR = m_vexX = m_vexB = 0;
        m_vvvv &= 7;
    }
    return true;
}

bool Decoder::parseEvex()
{
    if (m_rex || m_opsize || m_rep || m_lock)
        return false;
    m_evex = true;
    const quint8 p0 = next(), p1 = next(), p2 = next();
    m_vexR = (p0 & 0x80) ? 0 : 8;
    m_vexX = (p0 & 0x40) ? 0 : 8;
    m_evexX = (p0 & 0x40) ? 0 : 16;
    m_vexB = (p0 & 0x20) ? 0 : 8;
    m_vexRR = (p0 & 0x10) ? 0 : 16;
    m_vexMap = p0 & 7;
    m_vexW = p1 & 0x80;
    m_vvvv = (~p1 >> 3) & 15;
    m_pp = p1 & 3;
    m_zeroing = p2 & 0x80;
    const int ll = (p2 >> 5) & 3;
    m_vecBytes = 16 << std::min(ll, 2);
    m_broadcast = p2 & 0x10;
    m_vexVV = (p2 & 8) ? 0 : 16;
    m_aaa = p2 & 7;
    if (m_mode != 64) {
        m_vexR = m_vexX = m_vexB = m_vexRR = m_evexX = m_vexVV = 0;
        m_vvvv &= 7;
    }
    return true;
}

Instruction Decoder::invalid() const
{
    Instruction ins;
    ins.length = 1;
    ins.valid = false;
    if (m_text) {
        ins.mnemonic = QStringLiteral("db");
        ins.operands = m_available > 0 ? hex(m_data[0]) : QString();
    }
    return ins;
}

// A VEX/EVEX instruction we do not know: its length still follows from the encoding.
Instruction Decoder::unknownWithLength(int map, int op)
{
    if (!(map == 1 && op == 0x77))
        readModrm();
    if (map == 3 || (map == 1 && ((op >= 0x70 && op <= 0x73) || op == 0xC2 || (op >= 0xC4 && op <= 0xC6))))
        next();
    if (m_bad)
        return invalid();
    Instruction ins;
    ins.length = m_pos;
    ins.valid = false;
    if (m_text)
        ins.mnemonic = QStringLiteral("(bad)");
    return ins;
}

bool Decoder::x87(int op, QString &name, QStringList &operands)
{
    const int i = op - 0xD8;
    if (m_mod != 3) {
        const char *n = kX87Memory[i][m_reg];
        if (!n)
            return false;
        name = QLatin1String(n);
        if (m_text)
            operands << memory(kX87MemorySize[i][m_reg]);
        return true;
    }
    const auto st = [](int n) { return QStringLiteral("st(%1)").arg(n); };
    const char *special = nullptr;
    if (i == 1 && m_reg == 2 && m_rm == 0)
        special = "fnop";
    else if (i == 1 && m_reg >= 4)
        special = kD9Rows[m_reg - 4][m_rm];
    else if (i == 2 && m_reg == 5 && m_rm == 1)
        special = "fucompp";
    else if (i == 3 && m_reg == 4) {
        static const char *const kDb[8] = {"fneni", "fndisi", "fnclex", "fninit", "fnsetpm", nullptr, nullptr, nullptr};
        special = kDb[m_rm];
    } else if (i == 6 && m_reg == 3 && m_rm == 1)
        special = "fcompp";
    else if (i == 7 && m_reg == 4 && m_rm == 0) {
        name = QStringLiteral("fnstsw");
        operands << QStringLiteral("ax");
        return true;
    }
    if (special) {
        name = QLatin1String(special);
        return true;
    }
    if ((i == 1 && m_reg >= 2) || (i == 2 && m_reg >= 4) || (i == 3 && m_reg == 4) || (i == 6 && m_reg == 3)
        || (i == 7 && m_reg == 4))
        return false;
    const X87Register &r = kX87Register[i][m_reg];
    if (!r.name)
        return false;
    name = QLatin1String(r.name);
    if (m_text) {
        if (r.form == 1)
            operands << QStringLiteral("st") << st(m_rm);
        else if (r.form == 2)
            operands << st(m_rm) << QStringLiteral("st");
        else if (r.form == 3)
            operands << st(m_rm);
    }
    return true;
}

bool Decoder::group9(QString &name, std::string_view &ops)
{
    if (m_mod != 3) {
        switch (m_reg) {
        case 1:
            name = w() ? QStringLiteral("cmpxchg16b") : QStringLiteral("cmpxchg8b");
            ops = w() ? "Mo" : "Mq";
            return true;
        case 3: name = w() ? QStringLiteral("xrstors64") : QStringLiteral("xrstors"); ops = "M"; return true;
        case 4: name = w() ? QStringLiteral("xsavec64") : QStringLiteral("xsavec"); ops = "M"; return true;
        case 5: name = w() ? QStringLiteral("xsaves64") : QStringLiteral("xsaves"); ops = "M"; return true;
        case 6:
            name = m_opsize ? QStringLiteral("vmclear") : m_rep == 0xF3 ? QStringLiteral("vmxon") : QStringLiteral("vmptrld");
            ops = "Mq";
            return true;
        case 7: name = QStringLiteral("vmptrst"); ops = "Mq"; return true;
        }
        return false;
    }
    if (m_reg == 6) {
        name = QStringLiteral("rdrand");
        ops = "Rv";
        return true;
    }
    if (m_reg == 7) {
        name = m_rep == 0xF3 ? QStringLiteral("rdpid") : QStringLiteral("rdseed");
        ops = m_rep == 0xF3 ? "Rr" : "Rv";
        return true;
    }
    return false;
}

bool Decoder::group15(QString &name, std::string_view &ops)
{
    if (m_mod != 3) {
        if (m_vex) {
            if (m_reg != 2 && m_reg != 3)
                return false;
            name = m_reg == 2 ? QStringLiteral("vldmxcsr") : QStringLiteral("vstmxcsr");
            ops = "Md";
            return true;
        }
        if (m_opsize && m_reg >= 6) {
            name = m_reg == 6 ? QStringLiteral("clwb") : QStringLiteral("clflushopt");
            ops = "Mb";
            return true;
        }
        static const char *const kNames[8] = {"fxsave", "fxrstor", "ldmxcsr", "stmxcsr", "xsave", "xrstor", "xsaveopt", "clflush"};
        name = QLatin1String(kNames[m_reg]);
        if (w() && m_reg != 2 && m_reg != 3 && m_reg != 7)
            name += QLatin1String("64");
        ops = m_reg == 2 || m_reg == 3 ? "Md" : m_reg == 7 ? "Mb" : "M";
        return true;
    }
    if (m_vex)
        return false;
    if (m_rep == 0xF3) {
        static const char *const kNames[4] = {"rdfsbase", "rdgsbase", "wrfsbase", "wrgsbase"};
        if (m_reg == 5) {
            name = w() ? QStringLiteral("incsspq") : QStringLiteral("incsspd");
            ops = "Ry";
            m_rep = 0;
            return true;
        }
        if (m_reg > 3)
            return false;
        name = QLatin1String(kNames[m_reg]);
        ops = "Ry";
        m_rep = 0;
        return true;
    }
    static const char *const kFences[3] = {"lfence", "mfence", "sfence"};
    if (m_reg < 5)
        return false;
    name = QLatin1String(kFences[m_reg - 5]);
    ops = "";
    return true;
}

// AVX-512 opmask instructions (VEX 0F 41-4B, 90-99): kmovw, kortestq, kandd, ...
bool Decoder::maskInstruction(int op, QString &name, Entry &entry)
{
    if (m_pp > 1 && op != 0x92 && op != 0x93)
        return false;
    const QLatin1String suffix(m_pp == 0 ? (m_vexW ? "q" : "w") : (m_vexW ? "d" : "b"));
    const char *ops = nullptr;
    switch (op) {
    case 0x41: name = QStringLiteral("kand"); ops = "Kr,Kv,Km"; break;
    case 0x42: name = QStringLiteral("kandn"); ops = "Kr,Kv,Km"; break;
    case 0x44: name = QStringLiteral("knot"); ops = "Kr,Km"; break;
    case 0x45: name = QStringLiteral("kor"); ops = "Kr,Kv,Km"; break;
    case 0x46: name = QStringLiteral("kxnor"); ops = "Kr,Kv,Km"; break;
    case 0x47: name = QStringLiteral("kxor"); ops = "Kr,Kv,Km"; break;
    case 0x4A: name = QStringLiteral("kadd"); ops = "Kr,Kv,Km"; break;
    case 0x4B:
        name = QLatin1String(m_pp == 1 ? "kunpckbw" : m_vexW ? "kunpckdq" : "kunpckwd");
        entry = Entry{"@mask", "Kr,Kv,Km", VexOnly};
        return true;
    case 0x90: name = QStringLiteral("kmov"); ops = m_pp == 0 ? (m_vexW ? "Kr,Kq" : "Kr,Kw") : (m_vexW ? "Kr,Kd" : "Kr,Kb"); break;
    case 0x91: name = QStringLiteral("kmov"); ops = m_pp == 0 ? (m_vexW ? "Mq,Kr" : "Mw,Kr") : (m_vexW ? "Md,Kr" : "Mb,Kr"); break;
    case 0x92:
    case 0x93: {
        if (m_pp == 2 || (m_vexW && m_pp != 3))
            return false;
        name = QLatin1String(m_pp == 0 ? "kmovw" : m_pp == 1 ? "kmovb" : m_vexW ? "kmovq" : "kmovd");
        const bool wide = m_pp == 3 && m_vexW;
        entry = Entry{"@mask", op == 0x92 ? (wide ? "Kr,Rq" : "Kr,Rd") : (wide ? "Gq,Km" : "Gd,Km"), VexOnly};
        return true;
    }
    case 0x98: name = QStringLiteral("kortest"); ops = "Kr,Km"; break;
    case 0x99: name = QStringLiteral("ktest"); ops = "Kr,Km"; break;
    default: return false;
    }
    name += suffix;
    entry = Entry{"@mask", ops, VexOnly};
    return true;
}

Flow flowOf(QStringView name)
{
    if (name == u"jmp")
        return Flow::Jump;
    if (name == u"call")
        return Flow::Call;
    if (name.startsWith(u'j') || name.startsWith(u"loop") || name == u"xbegin")
        return Flow::Branch;
    if (name == u"ret" || name == u"retf" || name.startsWith(u"iret") || name == u"sysret" || name == u"sysexit")
        return Flow::Return;
    if (name == u"hlt" || name == u"int3" || name == u"ud2" || name == u"ud0" || name == u"ud1")
        return Flow::Stop;
    return Flow::Next;
}

Instruction Decoder::run()
{
    // Prefixes; a REX prefix only counts right before the opcode.
    for (;;) {
        if (m_pos >= m_available)
            return invalid();
        const quint8 b = m_data[m_pos];
        if (m_mode == 64 && (b & 0xF0) == 0x40) {
            m_rex = b;
            ++m_pos;
            continue;
        }
        switch (b) {
        case 0x26: case 0x2E: case 0x36: case 0x3E: m_segment = (b >> 3) & 3; break;
        case 0x64: m_segment = 4; break;
        case 0x65: m_segment = 5; break;
        case 0x66: m_opsize = true; break;
        case 0x67: m_adsize = true; break;
        case 0xF0: m_lock = true; break;
        case 0xF2: case 0xF3: m_rep = b; break;
        default: goto prefixesDone;
        }
        m_rex = 0;
        ++m_pos;
    }
prefixesDone:
    m_asz = m_mode == 64 ? (m_adsize ? 32 : 64) : m_mode == 32 ? (m_adsize ? 16 : 32) : (m_adsize ? 32 : 16);

    int op = next();
    int map = 0;
    if (op == 0x0F) {
        op = next();
        map = 1;
        if (op == 0x38 || op == 0x3A) {
            map = op == 0x38 ? 2 : 3;
            op = next();
        }
    } else if ((op == 0xC4 || op == 0xC5) && (m_mode == 64 || (peek() & 0xC0) == 0xC0)) {
        if (!parseVex(quint8(op)))
            return invalid();
        map = m_vexMap;
        op = next();
        if (map < 1 || map > 3)
            return invalid();
    } else if (op == 0x62 && (m_mode == 64 || (peek() & 0xC0) == 0xC0)) {
        if (!parseEvex())
            return invalid();
        map = m_vexMap;
        op = next();
        if (map == 5 || map == 6) // AVX512-FP16
            return m_bad ? invalid() : unknownWithLength(2, op);
        if (map < 1 || map > 3 || !(m_data[m_pos - 3] & 4)) // reserved map or P1 bit 2 clear
            return invalid();
    }
    if (m_bad)
        return invalid();

    Entry entry;
    QString name;
    QStringList operands; // x87 fills it directly
    std::string_view ops;
    const bool vector = m_vex || m_evex;
    bool stringOp = false;

    if (vector) {
        m_opsize = m_pp == 1;
        m_rep = m_pp == 2 ? 0xF3 : m_pp == 3 ? 0xF2 : 0;
    }

    // The entry.
    if (map == 0) {
        entry = kOne[op];
        stringOp = (op >= 0xA4 && op <= 0xA7) || (op >= 0xAA && op <= 0xAF) || (op >= 0x6C && op <= 0x6F);
    } else if (map == 1) {
        entry = kTwo[op];
    }
    const auto columnOf = [&]() {
        if (vector)
            return m_pp;
        return m_rep == 0xF3 ? 2 : m_rep == 0xF2 ? 3 : m_opsize ? 1 : 0;
    };
    bool fromSse = false;
    int column = 0;
    if (map >= 2 || (entry.name && std::strcmp(entry.name, "@sse") == 0)) {
        if (map == 2 && (op == 0xF0 || op == 0xF1) && !vector) { // movbe / crc32
            readModrm();
            if (m_rep == 0xF2) {
                m_rep = 0;
                entry = Entry{"crc32", op == 0xF0 ? "Gy,Eb" : "Gy,Ev"};
                if (op == 0xF0)
                    m_opsize = false;
            } else {
                entry = Entry{"movbe", op == 0xF0 ? "Gv,Mv" : "Mv,Gv"};
            }
        } else if (map == 2 && vector && m_pp == 1 && fmaName(op, false).size()) {
            name = fmaName(op, m_vexW);
            entry = Entry{"@named", (op & 0x0F) >= 8 && (op & 1) ? (m_vexW ? "Vo,Ho,Wq" : "Vo,Ho,Wd") : "Vx,Hx,Wx", VexOnly};
        } else {
            const Row *row = sseRow(map, op);
            column = columnOf();
            entry = row ? row->e[column] : Entry{};
            fromSse = true;
            if (!vector && column >= 2 && (!entry.name || (entry.flags & (VexOnly | EvexOnly))) && row
                && row->e[m_opsize ? 1 : 0].name) {
                // A REP prefix the instruction does not use.
                column = m_opsize ? 1 : 0;
                entry = row->e[column];
            }
            if (!vector) {
                if (column >= 2)
                    m_rep = 0;
                else if (column == 1)
                    m_opsize = false;
            }
        }
    }
    if (m_vex && map == 1 && maskInstruction(op, name, entry)) {
        fromSse = true;
    } else if (!entry.name) {
        if (vector)
            return unknownWithLength(map, op);
        return invalid();
    }

    std::string_view entryName = entry.name;
    ops = entry.ops;
    quint16 flags = entry.flags;

    // Special and grouped entries.
    if (entryName == "@jcc" || entryName == "@setcc" || entryName == "@cmovcc") {
        name = QLatin1String(entryName == "@jcc" ? "j" : entryName == "@setcc" ? "set" : "cmov") + QLatin1String(kCc[op & 15]);
    } else if (entryName == "@63") {
        if (m_mode == 64) {
            name = QStringLiteral("movsxd");
            ops = "Gv,Ed";
        } else {
            name = QStringLiteral("arpl");
        }
    } else if (entryName == "@90") {
        if (m_rex & 1) {
            name = QStringLiteral("xchg");
            ops = "Zv,rAX";
        } else if (m_rep == 0xF3) {
            name = QStringLiteral("pause");
            m_rep = 0;
        } else {
            name = m_opsize ? QStringLiteral("xchg") : QStringLiteral("nop");
            if (m_opsize)
                ops = "Zv,rAX";
        }
    } else if (entryName == "@jcxz") {
        name = m_asz == 16 ? QStringLiteral("jcxz") : m_asz == 32 ? QStringLiteral("jecxz") : QStringLiteral("jrcxz");
    } else if (entryName == "@x87") {
        readModrm();
        if (m_bad || !x87(op, name, operands))
            return invalid();
    } else if (entryName == "@77") {
        name = vector ? QLatin1String(m_vecBytes == 32 ? "vzeroall" : "vzeroupper") : QLatin1String("emms");
        if (vector)
            flags |= VexOnly;
    } else if (entryName == "@1e") {
        readModrm();
        if (m_rep == 0xF3 && m_mod == 3 && m_reg == 7 && (m_rm == 2 || m_rm == 3)) {
            name = m_rm == 2 ? QStringLiteral("endbr64") : QStringLiteral("endbr32");
            m_rep = 0;
        } else if (m_rep == 0xF3 && m_mod == 3 && m_reg == 1) {
            name = w() ? QStringLiteral("rdsspq") : QStringLiteral("rdsspd");
            ops = "Ry";
            m_rep = 0;
        } else {
            name = QStringLiteral("nop");
            ops = "Ev";
        }
    } else if (entryName == "@shift") {
        readModrm();
        static const char *const kNames[3][8] = {
            {nullptr, nullptr, "psrlw", nullptr, "psraw", nullptr, "psllw", nullptr},
            {nullptr, nullptr, "psrld", nullptr, "psrad", nullptr, "pslld", nullptr},
            {nullptr, nullptr, "psrlq", "psrldq", nullptr, nullptr, "psllq", "pslldq"},
        };
        const char *n = kNames[op - 0x71][m_reg];
        const bool sse = vector || m_opsize;
        if (!n || m_mod != 3 || (!sse && (m_reg == 3 || m_reg == 7)) || m_rep || (vector && m_pp != 1))
            return vector ? unknownWithLength(map, op) : invalid();
        name = QLatin1String(n);
        ops = sse ? "Hx,Ux,Ib" : "Nq,Ib";
        m_opsize = false;
    } else if (entryName == "@blsr") {
        if (!vector || m_pp != 0)
            return vector ? unknownWithLength(map, op) : invalid();
        readModrm();
        static const char *const kNames[4] = {nullptr, "blsr", "blsmsk", "blsi"};
        if (m_reg < 1 || m_reg > 3)
            return unknownWithLength(map, op);
        name = QLatin1String(kNames[m_reg]);
        ops = "By,Ey";
        flags |= VexOnly;
    } else if (entryName == "@named" || entryName == "@mask") {
        // name set above
    } else if (entryName[0] == '#') {
        readModrm();
        if (m_bad)
            return invalid();
        const int id = std::atoi(entry.name + 1);
        if (id == 8 && m_mod == 3) { // 0F 01 register forms
            static const struct { quint8 modrm; const char *name; } kForms[] = {
                {0xC1, "vmcall"}, {0xC2, "vmlaunch"}, {0xC3, "vmresume"}, {0xC4, "vmxoff"}, {0xC8, "monitor"},
                {0xC9, "mwait"}, {0xCA, "clac"}, {0xCB, "stac"}, {0xCF, "encls"}, {0xD0, "xgetbv"},
                {0xD1, "xsetbv"}, {0xD4, "vmfunc"}, {0xD5, "xend"}, {0xD6, "xtest"}, {0xD7, "enclu"},
                {0xD8, "vmrun"}, {0xD9, "vmmcall"}, {0xDA, "vmload"}, {0xDB, "vmsave"}, {0xDC, "stgi"},
                {0xDD, "clgi"}, {0xDE, "skinit"}, {0xDF, "invlpga"}, {0xEE, "rdpkru"}, {0xEF, "wrpkru"},
                {0xF8, "swapgs"}, {0xF9, "rdtscp"}, {0xFA, "monitorx"}, {0xFB, "mwaitx"}, {0xFC, "clzero"},
            };
            const int modrm = 0xC0 | (m_reg << 3) | m_rm;
            if (modrm == 0xE8 || modrm == 0xEA) {
                name = modrm == 0xEA ? QStringLiteral("saveprevssp")
                     : m_rep == 0xF3 ? QStringLiteral("setssbsy") : QStringLiteral("serialize");
                if (m_rep == 0xF3)
                    m_rep = 0;
                else if (modrm == 0xEA)
                    return invalid();
            }
            for (const auto &form : kForms)
                if (name.isEmpty() && form.modrm == modrm) {
                    name = QLatin1String(form.name);
                    break;
                }
            if (name.isEmpty() && m_reg != 4 && m_reg != 6)
                return invalid();
        }
        if (id == 8 && m_mod != 3 && m_reg == 5 && m_rep == 0xF3) {
            name = QStringLiteral("rstorssp");
            ops = "Mq";
            m_rep = 0;
        }
        if (name.isEmpty()) {
            if (id == 10) {
                if (!group9(name, ops))
                    return invalid();
            } else if (id == 14) {
                if (!group15(name, ops))
                    return vector ? unknownWithLength(map, op) : invalid();
                if (vector)
                    flags |= VexOnly;
            } else {
                const Entry &member = kGroups[id][m_reg];
                if (!member.name)
                    return invalid();
                entryName = alternative(member.name, m_mod == 3);
                if (entryName.empty() || ((id == 11 || id == 12) && m_reg == 7 && m_rm != 0))
                    return invalid();
                name = QString::fromLatin1(entryName.data(), qsizetype(entryName.size()));
                if (*member.ops)
                    ops = member.ops;
                flags |= member.flags;
            }
        }
    } else if (entryName[0] == '@') {
        return invalid();
    } else {
        // "a^b": without / with F3
        if (const size_t caret = entryName.find('^'); caret != std::string_view::npos) {
            if (m_rep == 0xF3) {
                entryName = entryName.substr(caret + 1);
                m_rep = 0;
            } else {
                entryName = entryName.substr(0, caret);
            }
            if (entryName.empty())
                return invalid();
        }
        if (entryName.find('|') != std::string_view::npos) {
            readModrm();
            entryName = alternative(entryName, m_mod == 3);
        }
        name = QString::fromLatin1(entryName.data(), qsizetype(entryName.size()));
    }

    if ((flags & I64) && m_mode == 64)
        return invalid();
    if (vector && !fromSse && !(flags & (VexOnly | EvexOnly)))
        return unknownWithLength(map, op);
    if (vector && (flags & NoVex))
        return unknownWithLength(map, op);
    if (!vector && (flags & (VexOnly | EvexOnly)))
        return invalid();
    if (!m_evex && (flags & EvexOnly))
        return unknownWithLength(map, op);
    if (vector && std::string_view(ops).find_first_of("PQN") != std::string_view::npos)
        return unknownWithLength(map, op);

    if (needsModrm(ops))
        readModrm();
    if (m_bad)
        return invalid();
    if (ops.find('|') != std::string_view::npos)
        ops = alternative(ops, m_mod == 3);

    // Operand size.
    if (m_mode == 64) {
        m_osz = (m_rex & 8) ? 64 : m_opsize ? 16 : 32;
        if (flags & F64)
            m_osz = 64;
        else if ((flags & D64) && !m_opsize)
            m_osz = 64;
    } else {
        m_osz = ((m_mode == 16) != m_opsize) ? 16 : 32;
    }

    // "a/b/c" by operand size or W.
    if (const int slash = int(name.indexOf(QLatin1Char('/'))); slash >= 0) {
        const QStringList parts = name.split(QLatin1Char('/'));
        int pick;
        if (flags & ByW)
            pick = w() && (m_mode == 64 || vector) ? 1 : 0;
        else
            pick = m_osz == 16 ? 0 : m_osz == 32 || parts.size() < 3 ? 1 : 2;
        name = parts.value(pick, parts.constLast());
    }
    if (vector && !(flags & (VexOnly | EvexOnly)))
        name.prepend(QLatin1Char('v'));
    if (m_evex) { // the names AVX-512 gave the integer moves and logic
        static const struct { int op; int pp; const char *w0, *w1; } kEvexNames[] = {
            {0x6F, 1, "vmovdqa32", "vmovdqa64"}, {0x7F, 1, "vmovdqa32", "vmovdqa64"},
            {0x6F, 2, "vmovdqu32", "vmovdqu64"}, {0x7F, 2, "vmovdqu32", "vmovdqu64"},
            {0xDB, 1, "vpandd", "vpandq"}, {0xDF, 1, "vpandnd", "vpandnq"},
            {0xEB, 1, "vpord", "vporq"}, {0xEF, 1, "vpxord", "vpxorq"},
        };
        static const struct { int op; const char *w0, *w1; } kEvexMap3[] = {
            {0x18, "vinsertf32x4", "vinsertf64x2"}, {0x19, "vextractf32x4", "vextractf64x2"},
            {0x38, "vinserti32x4", "vinserti64x2"}, {0x39, "vextracti32x4", "vextracti64x2"},
        };
        if (map == 1)
            for (const auto &e : kEvexNames)
                if (e.op == op && e.pp == m_pp)
                    name = QLatin1String(m_vexW ? e.w1 : e.w0);
        if (map == 3 && m_pp == 1)
            for (const auto &e : kEvexMap3)
                if (e.op == op)
                    name = QLatin1String(m_vexW ? e.w1 : e.w0);
    }

    const bool maskDestination = m_evex
        && (name.startsWith(QLatin1String("vpcmpeq")) || name.startsWith(QLatin1String("vpcmpgt"))
            || name.startsWith(QLatin1String("vcmp")));

    // Operands: immediates first (they follow the ModRM bytes), then the text.
    std::array<std::string_view, 5> tokens;
    int count = 0;
    for (size_t start = 0; start < ops.size() && count < 5;) {
        size_t end = ops.find(',', start);
        if (end == std::string_view::npos)
            end = ops.size();
        tokens[size_t(count++)] = ops.substr(start, end - start);
        start = end + 1;
    }
    std::array<quint64, 5> imm{};
    for (int i = 0; i < count; ++i) {
        const std::string_view t = tokens[size_t(i)];
        if (t == "Ib" || t == "Ibs" || t == "Lx" || t == "Jb")
            imm[size_t(i)] = readUnsigned(1);
        else if (t == "Iw")
            imm[size_t(i)] = readUnsigned(2);
        else if (t == "Iz" || t == "Jz")
            imm[size_t(i)] = readUnsigned(m_osz == 16 ? 2 : 4);
        else if (t == "Iv")
            imm[size_t(i)] = readUnsigned(m_osz / 8);
        else if (t == "Ob" || t == "Ov")
            imm[size_t(i)] = readUnsigned(m_asz / 8);
        else if (t == "Ap")
            imm[size_t(i)] = readUnsigned(m_osz == 16 ? 2 : 4) | (readUnsigned(2) << 32);
    }
    if (m_bad)
        return invalid();
    if ((flags & Predicate) && count > 0) {
        const quint64 value = imm[size_t(count - 1)];
        if (name.startsWith(QLatin1String("vpcmp"))) { // "vpcmp" + "lt" + "ub"
            static const char *const kPredicates[8] = {"eq", "lt", "le", nullptr, "neq", "nlt", "nle", nullptr};
            if (const char *predicate = kPredicates[value & 7]) {
                name.insert(5, QLatin1String(predicate));
                --count;
            }
        } else if (value < (vector ? 32u : 8u)) { // "cmp" + "nle" + "sd"
            static const char *const kPredicates[32] = {
                "eq", "lt", "le", "unord", "neq", "nlt", "nle", "ord", "eq_uq", "nge", "ngt", "false",
                "neq_oq", "ge", "gt", "true", "eq_os", "lt_oq", "le_oq", "unord_s", "neq_us", "nlt_uq",
                "nle_uq", "ord_s", "eq_us", "nge_uq", "ngt_uq", "false_os", "neq_os", "ge_oq", "gt_oq", "true_us"};
            name.insert(int(name.indexOf(QLatin1String("cmp"))) + 3, QLatin1String(kPredicates[value]));
            --count;
        }
    }

    Instruction ins;
    ins.length = m_pos;
    ins.valid = true;
    const quint64 nextAddress = m_address + quint64(m_pos);
    if (m_hasModrm && m_mod != 3) {
        if (m_rip)
            ins.memoryAddress = (nextAddress + quint64(m_disp)) & mask(m_asz);
        else if (m_base < 0 && m_index < 0)
            ins.memoryAddress = quint64(m_disp) & mask(m_asz);
    }
    const int rmVector = m_rm | extB() | (m_evex ? m_evexX : 0);
    const int regVector = m_reg | extR() | m_vexRR;
    const bool dropH = (name.endsWith(QLatin1String("movss")) || name.endsWith(QLatin1String("movsd"))) && m_mod != 3;
    for (int i = 0; i < count; ++i) {
        const std::string_view t = tokens[size_t(i)];
        const char kind = t[0];
        const char code = t.size() > 1 ? t[1] : 0;
        QString text;
        if (t == "Jb" || t == "Jz") {
            const int bytes = t == "Jb" ? 1 : (m_osz == 16 ? 2 : 4);
            const int shift = 64 - 8 * bytes;
            const qint64 rel = qint64(imm[size_t(i)] << shift) >> shift;
            const int bits = m_mode == 64 ? 64 : m_osz == 16 ? 16 : 32;
            ins.target = (nextAddress + quint64(rel)) & mask(bits);
            text = hex(*ins.target);
        } else if (t == "Ob" || t == "Ov") {
            ins.memoryAddress = imm[size_t(i)];
            if (m_text) {
                text = sizeName(t == "Ob" ? 1 : m_osz / 8);
                if (m_segment >= 0)
                    text += QLatin1String(kSegments[m_segment]) + QLatin1Char(':');
                text += QLatin1Char('[') + hex(imm[size_t(i)]) + QLatin1Char(']');
            }
        } else if (!m_text) {
            if ((kind == 'R' || kind == 'U' || kind == 'N' || t == "Km") && m_mod != 3)
                return invalid();
            if (kind == 'M' && (t.size() == 1 || (code >= 'a' && code <= 'z')) && m_mod == 3)
                return invalid();
            if (t == "Sw" && m_reg > 5)
                return invalid();
            continue;
        } else if (t == "AL" || t == "CL" || t == "DX" || t == "ES" || t == "CS" || t == "SS" || t == "DS"
                   || t == "FS" || t == "GS") {
            text = QString::fromLatin1(t.data(), qsizetype(t.size())).toLower();
        } else if (t == "1") {
            text = QStringLiteral("1");
        } else if (t == "rAX") {
            text = gpr(0, m_osz);
        } else if (t == "eAX") {
            text = gpr(0, m_osz == 16 ? 16 : 32);
        } else if (t == "X0") {
            text = QStringLiteral("xmm0");
        } else if (t == "Zb") {
            text = gpr((op & 7) | extB(), 8);
        } else if (t == "Zv") {
            text = gpr((op & 7) | extB(), m_osz);
        } else if (t == "Ib") {
            text = hex(imm[size_t(i)]);
        } else if (t == "Iw") {
            text = hex(imm[size_t(i)]);
        } else if (t == "Ibs" || t == "Iz") {
            const int bytes = t == "Ibs" ? 1 : (m_osz == 16 ? 2 : 4);
            const int shift = 64 - 8 * bytes;
            const quint64 value = quint64(qint64(imm[size_t(i)] << shift) >> shift) & mask(m_osz);
            text = hex(value);
            if (t == "Iz")
                ins.immediate = value;
        } else if (t == "Iv") {
            text = hex(imm[size_t(i)]);
            ins.immediate = imm[size_t(i)];
        } else if (t == "Ap") {
            text = hex(imm[size_t(i)] >> 32) + QLatin1Char(':') + hex(imm[size_t(i)] & 0xFFFFFFFF);
        } else if (t == "Lx") {
            text = vreg(int(imm[size_t(i)] >> 4) & (m_mode == 64 ? 15 : 7), m_vecBytes);
        } else if (t == "Sw") {
            if (m_reg > 5)
                return invalid();
            text = QLatin1String(kSegments[m_reg]);
        } else if (t == "Cd") {
            text = QStringLiteral("cr%1").arg(m_reg | extR());
        } else if (t == "Dd") {
            text = QStringLiteral("dr%1").arg(m_reg | extR());
        } else if (kind == 'E') {
            text = m_mod == 3 ? gpr(m_rm | extB(), gprBits(code)) : memory(gprBits(code) / 8);
        } else if (kind == 'G') {
            text = gpr(m_reg | extR(), gprBits(code));
        } else if (kind == 'R') {
            if (m_mod != 3)
                return invalid();
            text = gpr(m_rm | extB(), gprBits(code));
        } else if (kind == 'M') {
            if (m_mod == 3)
                return invalid();
            text = memory(memoryBytes(code));
        } else if (kind == 'B') {
            text = gpr(m_vvvv, gprBits(code));
        } else if (kind == 'V' && maskDestination && i == 0) {
            text = QStringLiteral("k%1").arg(m_reg);
        } else if (kind == 'V') {
            text = vreg(regVector, vectorRegBytes(code));
        } else if (kind == 'K') {
            if (code == 'r') {
                text = QStringLiteral("k%1").arg(m_reg);
            } else if (code == 'v') {
                text = QStringLiteral("k%1").arg(m_vvvv & 7);
            } else if (m_mod == 3) {
                text = QStringLiteral("k%1").arg(m_rm);
            } else if (code == 'm') {
                return invalid();
            } else {
                text = memory(memoryBytes(code));
            }
        } else if (kind == 'H') {
            if (!vector || dropH)
                continue;
            text = vreg(m_vvvv | m_vexVV, vectorRegBytes(code));
        } else if (kind == 'W' || kind == 'U') {
            if (m_mod == 3) {
                text = vreg(rmVector, vectorRegBytes(code));
            } else if (kind == 'U') {
                return invalid();
            } else if (m_evex && m_broadcast && code == 'x') {
                const int element = m_vexW ? 8 : 4;
                text = memory(element) + QStringLiteral("{1to%1}").arg(m_vecBytes / element);
            } else {
                text = memory(memoryBytes(code));
            }
        } else if (kind == 'P') {
            text = QStringLiteral("mm%1").arg(m_reg);
        } else if (kind == 'Q' || kind == 'N') {
            if (m_mod == 3)
                text = QStringLiteral("mm%1").arg(m_rm);
            else if (kind == 'N')
                return invalid();
            else
                text = memory(memoryBytes(code));
        } else {
            return invalid();
        }
        if (m_evex && operands.isEmpty()) {
            if (m_aaa)
                text += QStringLiteral("{k%1}").arg(m_aaa);
            if (m_zeroing)
                text += QStringLiteral("{z}");
        }
        operands << text;
    }

    ins.flow = flowOf(name);
    if (m_text) {
        QString prefix;
        if (m_lock)
            prefix = QStringLiteral("lock ");
        if (stringOp && m_rep) {
            const bool compares = name.startsWith(QLatin1String("cmps")) || name.startsWith(QLatin1String("scas"));
            prefix += m_rep == 0xF2 ? QLatin1String("repne ") : compares ? QLatin1String("repe ") : QLatin1String("rep ");
        } else if (m_rep == 0xF2 && map == 0 && (ins.flow == Flow::Jump || ins.flow == Flow::Call || ins.flow == Flow::Branch || name == QLatin1String("ret"))) {
            prefix += QLatin1String("bnd ");
        } else if (m_rep == 0xF3 && map == 0 && name == QLatin1String("ret")) {
            prefix += QLatin1String("repz ");
        }
        ins.mnemonic = prefix + name;
        ins.operands = operands.join(QLatin1String(", "));
    }
    return ins;
}

} // namespace

Instruction decode(const uchar *data, qint64 available, quint64 address, Mode mode, bool withText)
{
    return Decoder(data, available, address, mode, withText).run();
}

std::vector<Swept> sweep(const std::function<QByteArray(qint64, qint64)> &read, qint64 start, qint64 end,
                         quint64 address, Mode mode, const std::vector<qint64> &anchors,
                         const std::atomic_bool *cancelled)
{
    std::vector<Swept> result;
    end = std::min(end, start + qint64(0xFFFFFFF0));
    if (end <= start)
        return result;
    result.reserve(size_t(std::min<qint64>(end - start, 64 * 1024 * 1024) / 4));
    constexpr qint64 kChunk = 1024 * 1024;
    auto anchor = std::upper_bound(anchors.begin(), anchors.end(), start);
    QByteArray chunk;
    qint64 chunkStart = start;
    qint64 pos = start;
    while (pos < end) {
        if (pos + 16 > chunkStart + chunk.size() && chunkStart + chunk.size() < end + 15) {
            if (cancelled && cancelled->load())
                return {};
            chunkStart = pos;
            chunk = read(pos, std::min(kChunk, end + 15 - pos));
            if (chunk.isEmpty())
                break;
        }
        while (anchor != anchors.end() && *anchor <= pos)
            ++anchor;
        const qint64 limit = anchor != anchors.end() ? std::min(*anchor, end + 15) : end + 15;
        const qint64 at = pos - chunkStart;
        const qint64 available = std::min<qint64>(chunk.size() - at, limit - pos);
        const Instruction ins = decode(reinterpret_cast<const uchar *>(chunk.constData()) + at, available,
                                       address + quint64(pos - start), mode, false);
        Swept swept;
        swept.offset = quint32(pos - start);
        swept.length = quint8(ins.length);
        swept.flow = ins.flow;
        swept.valid = ins.valid;
        result.push_back(swept);
        pos += ins.length;
    }
    return result;
}

} // namespace wplus::X86
