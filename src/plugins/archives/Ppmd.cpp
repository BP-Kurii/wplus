#include "Ppmd.h"

#include <QCoreApplication>

#include <cstring>
#include <new>

namespace wplus::archives {

namespace {

constexpr unsigned kMaxOrder = 64;
constexpr quint32 kMaxMemory = quint32(1) << 30; // the most a PPMd model may take (from the archive's header)
constexpr unsigned kUnitSize = 12;
constexpr unsigned kIntBits = 7;
constexpr unsigned kPeriodBits = 7;
constexpr unsigned kBinScale = 1u << (kIntBits + kPeriodBits);
constexpr unsigned kMaxFreq = 124;
constexpr unsigned kNumIndexes = 4 + 4 + 4 + 26;
constexpr quint32 kTop = 1u << 24;
constexpr quint32 kBottom = 1u << 15;

constexpr quint8 kExpEscape[16] = {25, 14, 9, 7, 5, 5, 4, 4, 4, 3, 3, 3, 2, 2, 2, 2};
constexpr quint16 kInitBinEsc[8] = {0x3CDD, 0x1F3F, 0x59BF, 0x48F3, 0x64A1, 0x5ABC, 0x6632, 0x6051};

unsigned mean(unsigned prob)
{
    return (prob + (1u << (kPeriodBits - 2))) >> kPeriodBits;
}

// The parts of the model's memory: all of them are 12-byte units or pieces of them.
struct State
{
    quint8 symbol;
    quint8 freq;
    quint16 successorLow;
    quint16 successorHigh;
    quint32 successor() const { return quint32(successorLow) | (quint32(successorHigh) << 16); }
    void setSuccessor(quint32 value)
    {
        successorLow = quint16(value);
        successorHigh = quint16(value >> 16);
    }
};
struct Context
{
    quint16 numStats;
    quint16 summFreq;
    quint32 stats;
    quint32 suffix;
    State *oneState() { return reinterpret_cast<State *>(&summFreq); } // a context with one symbol keeps it inline
};
struct Node // a free block while the free lists are glued
{
    quint16 stamp;
    quint16 nu;
    quint32 next;
    quint32 prev;
};
static_assert(sizeof(State) == 6 && sizeof(Context) == 12 && sizeof(Node) == 12);

struct See
{
    quint16 summ;
    quint8 shift;
    quint8 count;
    void update()
    {
        if (shift < kPeriodBits && --count == 0) {
            summ = quint16(summ << 1);
            count = quint8(3 << shift++);
        }
    }
};

} // namespace

class Ppmd7Model
{
public:
    Ppmd7Model(ByteInput &input, quint32 size)
        : m_in(input)
        , m_size(size)
        , m_alignOffset(4 - (size & 3))
    {
        m_memory.reset(new (std::nothrow) quint8[size_t(m_alignOffset) + size + kUnitSize]());
        m_base = m_memory.get();
        unsigned k = 0;
        for (unsigned i = 0; i < kNumIndexes; ++i) {
            unsigned step = i >= 12 ? 4 : (i >> 2) + 1;
            do
                m_units2Indx[k++] = quint8(i);
            while (--step);
            m_indx2Units[i] = quint8(k);
        }
        m_ns2BsIndx[0] = 0 << 1;
        m_ns2BsIndx[1] = 1 << 1;
        std::memset(m_ns2BsIndx + 2, 2 << 1, 9);
        std::memset(m_ns2BsIndx + 11, 3 << 1, 256 - 11);
        unsigned i = 0;
        for (; i < 3; ++i)
            m_ns2Indx[i] = quint8(i);
        for (unsigned m = i, step = 1; i < 256; ++i) {
            m_ns2Indx[i] = quint8(m);
            if (--step == 0)
                step = (++m) - 2;
        }
        std::memset(m_hb2Flag, 0, 0x40);
        std::memset(m_hb2Flag + 0x40, 8, 0x100 - 0x40);
    }
    bool valid() const { return m_base != nullptr; }

    void init(unsigned maxOrder)
    {
        m_maxOrder = maxOrder;
        restart();
        m_dummySee.shift = kPeriodBits;
        m_dummySee.summ = 0;
        m_dummySee.count = 64;
    }

    // 7-Zip's range coder for 7z: a zero byte, then the code.
    bool startDecoding()
    {
        m_code = 0;
        m_range = 0xFFFFFFFF;
        if (nextByte() != 0)
            return false;
        for (int i = 0; i < 4; ++i)
            m_code = (m_code << 8) | nextByte();
        return m_code < 0xFFFFFFFF;
    }
    bool overran() const { return m_overrun > 8; }

    // The next symbol, -1 at the end mark, -2 if the data is damaged.
    int decodeSymbol();

private:
    // ------------------------------------------------ memory
    template <typename T>
    T *at(quint32 ref) const { return reinterpret_cast<T *>(m_base + ref); }
    quint32 ref(const void *p) const { return quint32(static_cast<const quint8 *>(p) - m_base); }
    Context *context(quint32 r) const { return at<Context>(r); }
    State *stats(const Context *c) const { return at<State>(c->stats); }
    Context *suffix(const Context *c) const { return at<Context>(c->suffix); }
    unsigned i2u(unsigned index) const { return m_indx2Units[index]; }
    unsigned u2i(unsigned nu) const { return m_units2Indx[nu - 1]; }

    void insertNode(void *node, unsigned index)
    {
        *static_cast<quint32 *>(node) = m_freeList[index];
        m_freeList[index] = ref(node);
    }
    void *removeNode(unsigned index)
    {
        quint32 *node = at<quint32>(m_freeList[index]);
        m_freeList[index] = *node;
        return node;
    }
    void splitBlock(void *ptr, unsigned oldIndex, unsigned newIndex)
    {
        const unsigned nu = i2u(oldIndex) - i2u(newIndex);
        quint8 *p = static_cast<quint8 *>(ptr) + kUnitSize * i2u(newIndex);
        unsigned i = u2i(nu);
        if (i2u(i) != nu) {
            const unsigned k = i2u(--i);
            insertNode(p + kUnitSize * k, nu - k - 1);
        }
        insertNode(p, i);
    }
    void glueFreeBlocks();
    void *allocUnitsRare(unsigned index);
    void *allocUnits(unsigned index)
    {
        if (m_freeList[index] != 0)
            return removeNode(index);
        const quint32 bytes = kUnitSize * i2u(index);
        if (bytes <= quint32(m_hiUnit - m_loUnit)) {
            void *p = m_loUnit;
            m_loUnit += bytes;
            return p;
        }
        return allocUnitsRare(index);
    }
    void *shrinkUnits(void *oldPtr, unsigned oldNu, unsigned newNu)
    {
        const unsigned i0 = u2i(oldNu);
        const unsigned i1 = u2i(newNu);
        if (i0 == i1)
            return oldPtr;
        if (m_freeList[i1] != 0) {
            void *p = removeNode(i1);
            std::memcpy(p, oldPtr, size_t(newNu) * kUnitSize);
            insertNode(oldPtr, i0);
            return p;
        }
        splitBlock(oldPtr, i0, i1);
        return oldPtr;
    }

    // ------------------------------------------------ model
    void restart();
    Context *createSuccessors(bool skip);
    void updateModel();
    void rescale();
    void nextContext()
    {
        Context *c = context(m_foundState->successor());
        if (m_orderFall == 0 && reinterpret_cast<quint8 *>(c) > m_text)
            m_minContext = m_maxContext = c;
        else
            updateModel();
    }
    void update1()
    {
        State *s = m_foundState;
        s->freq = quint8(s->freq + 4);
        m_minContext->summFreq = quint16(m_minContext->summFreq + 4);
        if (s[0].freq > s[-1].freq) {
            std::swap(s[0], s[-1]);
            m_foundState = --s;
            if (s->freq > kMaxFreq)
                rescale();
        }
        nextContext();
    }
    void update1First()
    {
        m_prevSuccess = 2u * m_foundState->freq > m_minContext->summFreq;
        m_runLength += int(m_prevSuccess);
        m_minContext->summFreq = quint16(m_minContext->summFreq + 4);
        m_foundState->freq = quint8(m_foundState->freq + 4);
        if (m_foundState->freq > kMaxFreq)
            rescale();
        nextContext();
    }
    void updateBin()
    {
        m_foundState->freq = quint8(m_foundState->freq + (m_foundState->freq < 128 ? 1 : 0));
        m_prevSuccess = 1;
        m_runLength++;
        nextContext();
    }
    void update2()
    {
        m_foundState->freq = quint8(m_foundState->freq + 4);
        m_minContext->summFreq = quint16(m_minContext->summFreq + 4);
        if (m_foundState->freq > kMaxFreq)
            rescale();
        m_runLength = m_initRl;
        updateModel();
    }
    See *makeEscFreq(unsigned numMasked, quint32 &escFreq)
    {
        const unsigned nonMasked = m_minContext->numStats - numMasked;
        if (m_minContext->numStats == 256) {
            escFreq = 1;
            return &m_dummySee;
        }
        See *see = m_see[m_ns2Indx[nonMasked - 1]]
                   + (nonMasked < unsigned(suffix(m_minContext)->numStats) - m_minContext->numStats)
                   + 2 * (m_minContext->summFreq < 11u * m_minContext->numStats) + 4 * (numMasked > nonMasked) + m_hiBitsFlag;
        const unsigned r = see->summ >> see->shift;
        see->summ = quint16(see->summ - r);
        escFreq = r + (r == 0);
        return see;
    }

    // ------------------------------------------------ range decoder
    quint32 nextByte()
    {
        const int b = m_in.get();
        if (b < 0) {
            ++m_overrun;
            return 0;
        }
        return quint32(b);
    }
    void normalize()
    {
        while (m_range < kTop) {
            m_code = (m_code << 8) | nextByte();
            m_range <<= 8;
        }
    }
    quint32 threshold(quint32 total) { return m_code / (m_range /= total); }
    void decode(quint32 start, quint32 size)
    {
        m_code -= start * m_range;
        m_range *= size;
        normalize();
    }
    int decodeBit(quint32 size0, quint32 total)
    {
        const quint32 bound = (m_range / total) * size0;
        int bit;
        if (m_code < bound) {
            bit = 0;
            m_range = bound;
        } else {
            bit = 1;
            m_code -= bound;
            m_range -= bound;
        }
        normalize();
        return bit;
    }

    ByteInput &m_in;
    quint32 m_code = 0;
    quint32 m_range = 0;
    int m_overrun = 0;

    std::unique_ptr<quint8[]> m_memory;
    quint8 *m_base = nullptr;
    quint32 m_size;
    quint32 m_alignOffset;
    Context *m_minContext = nullptr;
    Context *m_maxContext = nullptr;
    State *m_foundState = nullptr;
    unsigned m_orderFall = 0, m_initEsc = 0, m_prevSuccess = 0, m_maxOrder = 0, m_hiBitsFlag = 0;
    int m_runLength = 0, m_initRl = 0;
    quint32 m_glueCount = 0;
    quint8 *m_loUnit = nullptr, *m_hiUnit = nullptr, *m_text = nullptr, *m_unitsStart = nullptr;
    quint8 m_indx2Units[kNumIndexes];
    quint8 m_units2Indx[128];
    quint32 m_freeList[kNumIndexes] = {};
    quint8 m_ns2Indx[256], m_ns2BsIndx[256], m_hb2Flag[256];
    See m_dummySee{};
    See m_see[25][16];
    quint16 m_binSumm[128][64];
};

void Ppmd7Model::glueFreeBlocks()
{
    const quint32 head = m_alignOffset + m_size; // the spare unit after the memory
    quint32 n = head;
    m_glueCount = 255;

    // All free blocks into one doubly linked list.
    for (unsigned i = 0; i < kNumIndexes; ++i) {
        const quint16 nu = quint16(i2u(i));
        quint32 next = m_freeList[i];
        m_freeList[i] = 0;
        while (next != 0) {
            Node *node = at<Node>(next);
            node->next = n;
            at<Node>(n)->prev = next;
            n = next;
            next = *reinterpret_cast<const quint32 *>(node);
            node->stamp = 0;
            node->nu = nu;
        }
    }
    at<Node>(head)->stamp = 1;
    at<Node>(head)->next = n;
    at<Node>(n)->prev = head;
    if (m_loUnit != m_hiUnit)
        reinterpret_cast<Node *>(m_loUnit)->stamp = 1;

    // Neighbors glued together.
    while (n != head) {
        Node *node = at<Node>(n);
        quint32 nu = node->nu;
        for (;;) {
            Node *node2 = at<Node>(n) + nu;
            nu += node2->nu;
            if (node2->stamp != 0 || nu >= 0x10000)
                break;
            at<Node>(node2->prev)->next = node2->next;
            at<Node>(node2->next)->prev = node2->prev;
            node->nu = quint16(nu);
        }
        n = node->next;
    }

    // Back into the free lists.
    for (n = at<Node>(head)->next; n != head;) {
        Node *node = at<Node>(n);
        const quint32 next = node->next;
        unsigned nu = node->nu;
        for (; nu > 128; nu -= 128, node += 128)
            insertNode(node, kNumIndexes - 1);
        unsigned i = u2i(nu);
        if (i2u(i) != nu) {
            const unsigned k = i2u(--i);
            insertNode(node + k, nu - k - 1);
        }
        insertNode(node, i);
        n = next;
    }
}

void *Ppmd7Model::allocUnitsRare(unsigned index)
{
    if (m_glueCount == 0) {
        glueFreeBlocks();
        if (m_freeList[index] != 0)
            return removeNode(index);
    }
    unsigned i = index;
    do {
        if (++i == kNumIndexes) {
            const quint32 bytes = kUnitSize * i2u(index);
            m_glueCount--;
            if (quint32(m_unitsStart - m_text) > bytes) {
                m_unitsStart -= bytes;
                return m_unitsStart;
            }
            return nullptr;
        }
    } while (m_freeList[i] == 0);
    void *p = removeNode(i);
    splitBlock(p, i, index);
    return p;
}

void Ppmd7Model::restart()
{
    std::memset(m_freeList, 0, sizeof m_freeList);
    m_text = m_base + m_alignOffset;
    m_hiUnit = m_text + m_size;
    m_loUnit = m_unitsStart = m_hiUnit - m_size / 8 / kUnitSize * 7 * kUnitSize;
    m_glueCount = 0;

    m_orderFall = m_maxOrder;
    m_runLength = m_initRl = -int(m_maxOrder < 12 ? m_maxOrder : 12) - 1;
    m_prevSuccess = 0;

    m_hiUnit -= kUnitSize;
    m_minContext = m_maxContext = reinterpret_cast<Context *>(m_hiUnit);
    m_minContext->suffix = 0;
    m_minContext->numStats = 256;
    m_minContext->summFreq = 256 + 1;
    m_foundState = reinterpret_cast<State *>(m_loUnit);
    m_loUnit += kUnitSize * (256 / 2);
    m_minContext->stats = ref(m_foundState);
    for (unsigned i = 0; i < 256; ++i) {
        State *s = &m_foundState[i];
        s->symbol = quint8(i);
        s->freq = 1;
        s->setSuccessor(0);
    }
    for (unsigned i = 0; i < 128; ++i)
        for (unsigned k = 0; k < 8; ++k) {
            const quint16 value = quint16(kBinScale - kInitBinEsc[k] / (i + 2));
            for (unsigned m = 0; m < 64; m += 8)
                m_binSumm[i][k + m] = value;
        }
    for (unsigned i = 0; i < 25; ++i)
        for (unsigned k = 0; k < 16; ++k) {
            See &s = m_see[i][k];
            s.shift = kPeriodBits - 4;
            s.summ = quint16((5 * i + 10) << s.shift);
            s.count = 4;
        }
}

Context *Ppmd7Model::createSuccessors(bool skip)
{
    Context *c = m_minContext;
    const quint32 upBranch = m_foundState->successor();
    State *ps[kMaxOrder];
    unsigned numPs = 0;
    if (!skip)
        ps[numPs++] = m_foundState;
    while (c->suffix) {
        c = suffix(c);
        State *s;
        if (c->numStats != 1) {
            for (s = stats(c); s->symbol != m_foundState->symbol; ++s) {
            }
        } else {
            s = c->oneState();
        }
        const quint32 successor = s->successor();
        if (successor != upBranch) {
            c = context(successor);
            if (numPs == 0)
                return c;
            break;
        }
        if (numPs >= kMaxOrder)
            return nullptr; // damaged data: deeper than any order
        ps[numPs++] = s;
    }

    State upState;
    upState.symbol = *at<quint8>(upBranch);
    upState.setSuccessor(upBranch + 1);
    if (c->numStats == 1) {
        upState.freq = c->oneState()->freq;
    } else {
        State *s;
        for (s = stats(c); s->symbol != upState.symbol; ++s) {
        }
        const quint32 cf = s->freq - 1u;
        const quint32 s0 = c->summFreq - c->numStats - cf;
        upState.freq = quint8(1 + ((2 * cf <= s0) ? (5 * cf > s0) : ((2 * cf + 3 * s0 - 1) / (2 * s0))));
    }
    do {
        Context *c1;
        if (m_hiUnit != m_loUnit) {
            m_hiUnit -= kUnitSize;
            c1 = reinterpret_cast<Context *>(m_hiUnit);
        } else if (m_freeList[0] != 0) {
            c1 = static_cast<Context *>(removeNode(0));
        } else {
            c1 = static_cast<Context *>(allocUnitsRare(0));
            if (!c1)
                return nullptr;
        }
        c1->numStats = 1;
        *c1->oneState() = upState;
        c1->suffix = ref(c);
        ps[--numPs]->setSuccessor(ref(c1));
        c = c1;
    } while (numPs != 0);
    return c;
}

void Ppmd7Model::updateModel()
{
    quint32 fSuccessor = m_foundState->successor();
    if (m_foundState->freq < kMaxFreq / 4 && m_minContext->suffix != 0) {
        Context *c = suffix(m_minContext);
        if (c->numStats == 1) {
            State *s = c->oneState();
            if (s->freq < 32)
                s->freq++;
        } else {
            State *s = stats(c);
            if (s->symbol != m_foundState->symbol) {
                do
                    ++s;
                while (s->symbol != m_foundState->symbol);
                if (s[0].freq >= s[-1].freq) {
                    std::swap(s[0], s[-1]);
                    --s;
                }
            }
            if (s->freq < kMaxFreq - 9) {
                s->freq = quint8(s->freq + 2);
                c->summFreq = quint16(c->summFreq + 2);
            }
        }
    }

    if (m_orderFall == 0) {
        m_minContext = m_maxContext = createSuccessors(true);
        if (!m_minContext) {
            restart();
            return;
        }
        m_foundState->setSuccessor(ref(m_minContext));
        return;
    }

    *m_text++ = m_foundState->symbol;
    quint32 successor = ref(m_text);
    if (m_text >= m_unitsStart) {
        restart();
        return;
    }
    if (fSuccessor) {
        if (fSuccessor <= successor) { // still a pointer into the text: make the contexts
            Context *cs = createSuccessors(false);
            if (!cs) {
                restart();
                return;
            }
            fSuccessor = ref(cs);
        }
        if (--m_orderFall == 0) {
            successor = fSuccessor;
            m_text -= (m_maxContext != m_minContext);
        }
    } else {
        m_foundState->setSuccessor(successor);
        fSuccessor = ref(m_minContext);
    }

    const unsigned ns = m_minContext->numStats;
    const unsigned s0 = m_minContext->summFreq - ns - (m_foundState->freq - 1u);
    for (Context *c = m_maxContext; c != m_minContext; c = suffix(c)) {
        const unsigned ns1 = c->numStats;
        if (ns1 != 1) {
            if ((ns1 & 1) == 0) { // the states fill their units: one more
                const unsigned oldNu = ns1 >> 1;
                const unsigned i = u2i(oldNu);
                if (i != u2i(oldNu + 1)) {
                    void *p = allocUnits(i + 1);
                    if (!p) {
                        restart();
                        return;
                    }
                    void *oldPtr = stats(c);
                    std::memcpy(p, oldPtr, size_t(oldNu) * kUnitSize);
                    insertNode(oldPtr, i);
                    c->stats = ref(p);
                }
            }
            c->summFreq = quint16(c->summFreq + (2 * ns1 < ns) + 2 * ((4 * ns1 <= ns) & (c->summFreq <= 8 * ns1)));
        } else {
            State *s = static_cast<State *>(allocUnits(0));
            if (!s) {
                restart();
                return;
            }
            *s = *c->oneState();
            c->stats = ref(s);
            if (s->freq < kMaxFreq / 4 - 1)
                s->freq = quint8(s->freq << 1);
            else
                s->freq = kMaxFreq - 4;
            c->summFreq = quint16(s->freq + m_initEsc + (ns > 3));
        }
        quint32 cf = 2 * quint32(m_foundState->freq) * (c->summFreq + 6u);
        const quint32 sf = quint32(s0) + c->summFreq;
        if (cf < 6 * sf) {
            cf = 1 + (cf > sf) + (cf >= 4 * sf);
            c->summFreq = quint16(c->summFreq + 3);
        } else {
            cf = 4 + (cf >= 9 * sf) + (cf >= 12 * sf) + (cf >= 15 * sf);
            c->summFreq = quint16(c->summFreq + cf);
        }
        State *s = stats(c) + ns1;
        s->setSuccessor(successor);
        s->symbol = m_foundState->symbol;
        s->freq = quint8(cf);
        c->numStats = quint16(ns1 + 1);
    }
    m_maxContext = m_minContext = context(fSuccessor);
}

void Ppmd7Model::rescale()
{
    State *firstState = stats(m_minContext);
    State *s = m_foundState;
    {
        const State found = *s; // to the front
        for (; s != firstState; --s)
            s[0] = s[-1];
        *s = found;
    }
    unsigned escFreq = m_minContext->summFreq - s->freq;
    s->freq = quint8(s->freq + 4);
    const unsigned adder = m_orderFall != 0;
    s->freq = quint8((s->freq + adder) >> 1);
    unsigned sumFreq = s->freq;

    unsigned i = m_minContext->numStats - 1u;
    do {
        escFreq -= (++s)->freq;
        s->freq = quint8((s->freq + adder) >> 1);
        sumFreq += s->freq;
        if (s[0].freq > s[-1].freq) {
            State *s1 = s;
            const State moved = *s1;
            do
                s1[0] = s1[-1];
            while (--s1 != firstState && moved.freq > s1[-1].freq);
            *s1 = moved;
        }
    } while (--i);

    if (s->freq == 0) {
        const unsigned numStats = m_minContext->numStats;
        do
            ++i;
        while ((--s)->freq == 0);
        escFreq += i;
        m_minContext->numStats = quint16(m_minContext->numStats - i);
        if (m_minContext->numStats == 1) {
            State only = *firstState;
            do {
                only.freq = quint8(only.freq - (only.freq >> 1));
                escFreq >>= 1;
            } while (escFreq > 1);
            insertNode(firstState, u2i((numStats + 1) >> 1));
            *(m_foundState = m_minContext->oneState()) = only;
            return;
        }
        const unsigned n0 = (numStats + 1) >> 1;
        const unsigned n1 = (m_minContext->numStats + 1u) >> 1;
        if (n0 != n1)
            m_minContext->stats = ref(shrinkUnits(firstState, n0, n1));
    }
    m_minContext->summFreq = quint16(sumFreq + escFreq - (escFreq >> 1));
    m_foundState = stats(m_minContext);
}

int Ppmd7Model::decodeSymbol()
{
    qint8 charMask[256];
    if (m_minContext->numStats != 1) {
        State *s = stats(m_minContext);
        quint32 count = threshold(m_minContext->summFreq);
        quint32 hiCnt = s->freq;
        if (count < hiCnt) {
            decode(0, s->freq);
            m_foundState = s;
            const quint8 symbol = s->symbol;
            update1First();
            return symbol;
        }
        m_prevSuccess = 0;
        unsigned i = m_minContext->numStats - 1u;
        do {
            if ((hiCnt += (++s)->freq) > count) {
                decode(hiCnt - s->freq, s->freq);
                m_foundState = s;
                const quint8 symbol = s->symbol;
                update1();
                return symbol;
            }
        } while (--i);
        if (count >= m_minContext->summFreq)
            return -2;
        m_hiBitsFlag = m_hb2Flag[m_foundState->symbol];
        decode(hiCnt, m_minContext->summFreq - hiCnt);
        std::memset(charMask, -1, sizeof charMask);
        charMask[s->symbol] = 0;
        i = m_minContext->numStats - 1u;
        do
            charMask[(--s)->symbol] = 0;
        while (--i);
    } else {
        State *one = m_minContext->oneState();
        m_hiBitsFlag = m_hb2Flag[m_foundState->symbol];
        quint16 &prob = m_binSumm[one->freq - 1][m_prevSuccess + m_ns2BsIndx[suffix(m_minContext)->numStats - 1] + m_hiBitsFlag
                                                 + 2 * m_hb2Flag[one->symbol] + ((m_runLength >> 26) & 0x20)];
        if (decodeBit(prob, kBinScale) == 0) {
            prob = quint16(prob + (1u << kIntBits) - mean(prob));
            m_foundState = one;
            const quint8 symbol = one->symbol;
            updateBin();
            return symbol;
        }
        prob = quint16(prob - mean(prob));
        m_initEsc = kExpEscape[prob >> 10];
        std::memset(charMask, -1, sizeof charMask);
        charMask[one->symbol] = 0;
        m_prevSuccess = 0;
    }
    for (;;) {
        State *ps[256];
        const unsigned numMasked = m_minContext->numStats;
        do {
            m_orderFall++;
            if (!m_minContext->suffix)
                return -1;
            m_minContext = suffix(m_minContext);
        } while (m_minContext->numStats == numMasked);
        quint32 hiCnt = 0;
        State *s = stats(m_minContext);
        unsigned i = 0;
        const unsigned num = m_minContext->numStats - numMasked;
        do {
            const int k = charMask[s->symbol];
            hiCnt += s->freq & unsigned(k);
            ps[i] = s++;
            i -= unsigned(k);
        } while (i != num);

        quint32 freqSum = 0;
        See *see = makeEscFreq(numMasked, freqSum);
        freqSum += hiCnt;
        const quint32 count = threshold(freqSum);
        if (count < hiCnt) {
            State **pps = ps;
            for (hiCnt = 0; (hiCnt += (*pps)->freq) <= count; ++pps) {
            }
            s = *pps;
            decode(hiCnt - s->freq, s->freq);
            see->update();
            m_foundState = s;
            const quint8 symbol = s->symbol;
            update2();
            return symbol;
        }
        if (count >= freqSum)
            return -2;
        decode(hiCnt, freqSum - hiCnt);
        see->summ = quint16(see->summ + freqSum);
        do
            charMask[ps[--i]->symbol] = 0;
        while (i != 0);
    }
}

// ---------------------------------------------------------------- decoder

Ppmd7Decoder::Ppmd7Decoder(ByteInput &input, int order, quint32 memory, qint64 size)
    : m_in(input)
    , m_order(order)
    , m_memory(memory)
    , m_size(size)
{
}

Ppmd7Decoder::~Ppmd7Decoder() = default;

bool Ppmd7Decoder::start()
{
    m_started = true;
    const auto damaged = [this] {
        m_error = QCoreApplication::translate("wplus::archives", "The compressed data is damaged.");
        return false;
    };
    // 7-Zip's limits: order 2..64, at least 2 KB (the root context's states), at most 4 GB - 36.
    if (m_order < 2 || m_order > int(kMaxOrder) || m_memory < (1u << 11) || m_memory > 0xFFFFFFFFu - 12 * 3 || m_size < 0)
        return damaged();
    // The model's memory comes from the archive's header: a file of a few bytes could ask for
    // 4 GB, all of it zeroed at once. 7-Zip's -mx9 uses 192 MB; more than 1 GB is refused.
    if (m_memory > kMaxMemory) {
        m_error = QCoreApplication::translate("wplus::archives", "Not enough memory to unpack (%1 MB).").arg(m_memory >> 20);
        return false;
    }
    m_model = std::make_unique<Ppmd7Model>(m_in, m_memory);
    if (!m_model->valid()) {
        m_error = QCoreApplication::translate("wplus::archives", "Not enough memory to unpack (%1 MB).").arg(m_memory >> 20);
        return false;
    }
    if (!m_model->startDecoding())
        return damaged();
    m_model->init(unsigned(m_order));
    return true;
}

qint64 Ppmd7Decoder::read(char *out, qint64 max)
{
    if (!m_error.isEmpty())
        return -1;
    if (!m_started && !start())
        return -1;
    qint64 n = 0;
    while (n < max && m_done < m_size) {
        const int symbol = m_model->decodeSymbol();
        if (symbol < 0 || m_model->overran()) {
            m_error = QCoreApplication::translate("wplus::archives", "The compressed data is damaged.");
            return n > 0 ? n : -1;
        }
        out[n++] = char(symbol);
        ++m_done;
    }
    return n;
}

// ================================================================ variant I revision 1 (ZIP)

namespace {

constexpr unsigned kMaxOrder8 = 16;
constexpr quint32 kEmptyNode = 0xFFFFFFFF;

struct Context8
{
    quint8 numStats; // the number of states - 1 (0: one state, kept inline)
    quint8 flags;
    quint16 summFreq;
    quint32 stats;
    quint32 suffix;
    State *oneState() { return reinterpret_cast<State *>(&summFreq); }
};
struct Node8
{
    quint32 stamp;
    quint32 next;
    quint32 nu;
};
static_assert(sizeof(Context8) == 12 && sizeof(Node8) == 12);

} // namespace

class Ppmd8Model
{
public:
    enum Restore { Restart = 0, CutOff = 1 };

    Ppmd8Model(ByteInput &input, quint32 size)
        : m_in(input)
        , m_size(size)
        , m_alignOffset(4 - (size & 3))
    {
        m_memory.reset(new (std::nothrow) quint8[size_t(m_alignOffset) + size + kUnitSize]());
        m_base = m_memory.get();
        unsigned k = 0;
        for (unsigned i = 0; i < kNumIndexes; ++i) {
            unsigned step = i >= 12 ? 4 : (i >> 2) + 1;
            do
                m_units2Indx[k++] = quint8(i);
            while (--step);
            m_indx2Units[i] = quint8(k);
        }
        m_ns2BsIndx[0] = 0 << 1;
        m_ns2BsIndx[1] = 1 << 1;
        std::memset(m_ns2BsIndx + 2, 2 << 1, 9);
        std::memset(m_ns2BsIndx + 11, 3 << 1, 256 - 11);
        unsigned i = 0;
        for (; i < 5; ++i)
            m_ns2Indx[i] = quint8(i);
        for (unsigned m = i, step = 1; i < 260; ++i) {
            m_ns2Indx[i] = quint8(m);
            if (--step == 0)
                step = (++m) - 4;
        }
    }
    bool valid() const { return m_base != nullptr; }

    void init(unsigned maxOrder, unsigned restore)
    {
        m_maxOrder = maxOrder;
        m_restore = restore;
        restart();
        m_dummySee.shift = kPeriodBits;
        m_dummySee.summ = 0;
        m_dummySee.count = 64;
    }

    bool startDecoding()
    {
        m_low = 0;
        m_range = 0xFFFFFFFF;
        m_code = 0;
        for (int i = 0; i < 4; ++i)
            m_code = (m_code << 8) | nextByte();
        return m_code < 0xFFFFFFFF;
    }
    bool overran() const { return m_overrun > 8; }
    int decodeSymbol();

private:
    template <typename T>
    T *at(quint32 ref) const { return reinterpret_cast<T *>(m_base + ref); }
    quint32 ref(const void *p) const { return quint32(static_cast<const quint8 *>(p) - m_base); }
    Context8 *context(quint32 r) const { return at<Context8>(r); }
    State *stats(const Context8 *c) const { return at<State>(c->stats); }
    Context8 *suffix(const Context8 *c) const { return at<Context8>(c->suffix); }
    unsigned i2u(unsigned index) const { return m_indx2Units[index]; }
    unsigned u2i(unsigned nu) const { return m_units2Indx[nu - 1]; }

    void insertNode(void *p, unsigned index)
    {
        Node8 *node = static_cast<Node8 *>(p);
        node->stamp = kEmptyNode;
        node->next = m_freeList[index];
        node->nu = i2u(index);
        m_freeList[index] = ref(node);
        m_stamps[index]++;
    }
    void *removeNode(unsigned index)
    {
        Node8 *node = at<Node8>(m_freeList[index]);
        m_freeList[index] = node->next;
        m_stamps[index]--;
        return node;
    }
    void splitBlock(void *ptr, unsigned oldIndex, unsigned newIndex)
    {
        const unsigned nu = i2u(oldIndex) - i2u(newIndex);
        quint8 *p = static_cast<quint8 *>(ptr) + kUnitSize * i2u(newIndex);
        unsigned i = u2i(nu);
        if (i2u(i) != nu) {
            const unsigned k = i2u(--i);
            insertNode(p + kUnitSize * k, nu - k - 1);
        }
        insertNode(p, i);
    }
    void glueFreeBlocks();
    void *allocUnitsRare(unsigned index);
    void *allocUnits(unsigned index)
    {
        if (m_freeList[index] != 0)
            return removeNode(index);
        const quint32 bytes = kUnitSize * i2u(index);
        if (bytes <= quint32(m_hiUnit - m_loUnit)) {
            void *p = m_loUnit;
            m_loUnit += bytes;
            return p;
        }
        return allocUnitsRare(index);
    }
    void *shrinkUnits(void *oldPtr, unsigned oldNu, unsigned newNu)
    {
        const unsigned i0 = u2i(oldNu);
        const unsigned i1 = u2i(newNu);
        if (i0 == i1)
            return oldPtr;
        if (m_freeList[i1] != 0) {
            void *p = removeNode(i1);
            std::memcpy(p, oldPtr, size_t(newNu) * kUnitSize);
            insertNode(oldPtr, i0);
            return p;
        }
        splitBlock(oldPtr, i0, i1);
        return oldPtr;
    }
    void freeUnits(void *p, unsigned nu) { insertNode(p, u2i(nu)); }
    void specialFreeUnit(void *p)
    {
        if (static_cast<quint8 *>(p) != m_unitsStart)
            insertNode(p, 0);
        else
            m_unitsStart += kUnitSize;
    }
    void *moveUnitsUp(void *oldPtr, unsigned nu)
    {
        const unsigned index = u2i(nu);
        if (static_cast<quint8 *>(oldPtr) > m_unitsStart + 16 * 1024 || ref(oldPtr) > m_freeList[index])
            return oldPtr;
        void *p = removeNode(index);
        std::memcpy(p, oldPtr, size_t(nu) * kUnitSize);
        if (static_cast<quint8 *>(oldPtr) != m_unitsStart)
            insertNode(oldPtr, index);
        else
            m_unitsStart += kUnitSize * i2u(index);
        return p;
    }
    void expandTextArea();
    quint32 usedMemory() const
    {
        quint32 v = 0;
        for (unsigned i = 0; i < kNumIndexes; ++i)
            v += m_stamps[i] * i2u(i);
        return m_size - quint32(m_hiUnit - m_loUnit) - quint32(m_unitsStart - m_text) - kUnitSize * v;
    }

    void restart();
    void refresh(Context8 *c, unsigned oldNu, unsigned scale);
    quint32 cutOff(Context8 *c, unsigned order);
    void restoreModel(Context8 *c1);
    Context8 *createSuccessors(bool skip, State *s1, Context8 *c);
    Context8 *reduceOrder(State *s1, Context8 *c);
    void updateModel();
    void rescale();
    void nextContext()
    {
        Context8 *c = context(m_foundState->successor());
        if (m_orderFall == 0 && reinterpret_cast<quint8 *>(c) >= m_unitsStart) {
            m_minContext = m_maxContext = c;
        } else {
            updateModel();
            m_minContext = m_maxContext;
        }
    }
    void update1()
    {
        State *s = m_foundState;
        s->freq = quint8(s->freq + 4);
        m_minContext->summFreq = quint16(m_minContext->summFreq + 4);
        if (s[0].freq > s[-1].freq) {
            std::swap(s[0], s[-1]);
            m_foundState = --s;
            if (s->freq > kMaxFreq)
                rescale();
        }
        nextContext();
    }
    void update1First()
    {
        m_prevSuccess = 2u * m_foundState->freq >= m_minContext->summFreq;
        m_runLength += int(m_prevSuccess);
        m_minContext->summFreq = quint16(m_minContext->summFreq + 4);
        m_foundState->freq = quint8(m_foundState->freq + 4);
        if (m_foundState->freq > kMaxFreq)
            rescale();
        nextContext();
    }
    void updateBin()
    {
        m_foundState->freq = quint8(m_foundState->freq + (m_foundState->freq < 196 ? 1 : 0));
        m_prevSuccess = 1;
        m_runLength++;
        nextContext();
    }
    void update2()
    {
        m_minContext->summFreq = quint16(m_minContext->summFreq + 4);
        m_foundState->freq = quint8(m_foundState->freq + 4);
        if (m_foundState->freq > kMaxFreq)
            rescale();
        m_runLength = m_initRl;
        updateModel();
        m_minContext = m_maxContext;
    }
    See *makeEscFreq(unsigned numMasked, quint32 &escFreq)
    {
        if (m_minContext->numStats == 0xFF) {
            escFreq = 1;
            return &m_dummySee;
        }
        const unsigned ns = m_minContext->numStats;
        See *see = m_see[unsigned(m_ns2Indx[ns + 2]) - 3] + (m_minContext->summFreq > 11 * (ns + 1))
                   + 2 * unsigned(2 * ns < unsigned(suffix(m_minContext)->numStats) + numMasked) + m_minContext->flags;
        const unsigned r = see->summ >> see->shift;
        see->summ = quint16(see->summ - r);
        escFreq = r + (r == 0);
        return see;
    }

    // Dmitry Subbotin's carry-less range coder.
    quint32 nextByte()
    {
        const int b = m_in.get();
        if (b < 0) {
            ++m_overrun;
            return 0;
        }
        return quint32(b);
    }
    quint32 threshold(quint32 total) { return m_code / (m_range /= total); }
    void decode(quint32 start, quint32 size)
    {
        start *= m_range;
        m_low += start;
        m_code -= start;
        m_range *= size;
        for (;;) {
            if ((m_low ^ (m_low + m_range)) >= kTop) {
                if (m_range >= kBottom)
                    break;
                m_range = (0 - m_low) & (kBottom - 1);
            }
            m_code = (m_code << 8) | nextByte();
            m_range <<= 8;
            m_low <<= 8;
        }
    }

    ByteInput &m_in;
    quint32 m_code = 0, m_range = 0, m_low = 0;
    int m_overrun = 0;

    std::unique_ptr<quint8[]> m_memory;
    quint8 *m_base = nullptr;
    quint32 m_size;
    quint32 m_alignOffset;
    Context8 *m_minContext = nullptr;
    Context8 *m_maxContext = nullptr;
    State *m_foundState = nullptr;
    unsigned m_orderFall = 0, m_initEsc = 0, m_prevSuccess = 0, m_maxOrder = 0, m_restore = 0;
    int m_runLength = 0, m_initRl = 0;
    quint32 m_glueCount = 0;
    quint8 *m_loUnit = nullptr, *m_hiUnit = nullptr, *m_text = nullptr, *m_unitsStart = nullptr;
    quint8 m_indx2Units[kNumIndexes];
    quint8 m_units2Indx[128];
    quint32 m_freeList[kNumIndexes] = {};
    quint32 m_stamps[kNumIndexes] = {};
    quint8 m_ns2BsIndx[256], m_ns2Indx[260];
    See m_dummySee{};
    See m_see[24][32];
    quint16 m_binSumm[25][64];
};

void Ppmd8Model::glueFreeBlocks()
{
    quint32 head = 0;
    quint32 *prev = &head;
    m_glueCount = 1 << 13;
    std::memset(m_stamps, 0, sizeof m_stamps);
    if (m_loUnit != m_hiUnit)
        reinterpret_cast<Node8 *>(m_loUnit)->stamp = 0;

    // Neighbors glued together, the blocks kept in one list.
    for (unsigned i = 0; i < kNumIndexes; ++i) {
        quint32 next = m_freeList[i];
        m_freeList[i] = 0;
        while (next != 0) {
            Node8 *node = at<Node8>(next);
            if (node->nu != 0) {
                *prev = next;
                prev = &node->next;
                Node8 *node2;
                while ((node2 = node + node->nu)->stamp == kEmptyNode) {
                    node->nu += node2->nu;
                    node2->nu = 0;
                }
            }
            next = node->next;
        }
    }
    *prev = 0;

    // Back into the free lists.
    while (head != 0) {
        Node8 *node = at<Node8>(head);
        head = node->next;
        unsigned nu = node->nu;
        if (nu == 0)
            continue;
        for (; nu > 128; nu -= 128, node += 128)
            insertNode(node, kNumIndexes - 1);
        unsigned i = u2i(nu);
        if (i2u(i) != nu) {
            const unsigned k = i2u(--i);
            insertNode(node + k, nu - k - 1);
        }
        insertNode(node, i);
    }
}

void *Ppmd8Model::allocUnitsRare(unsigned index)
{
    if (m_glueCount == 0) {
        glueFreeBlocks();
        if (m_freeList[index] != 0)
            return removeNode(index);
    }
    unsigned i = index;
    do {
        if (++i == kNumIndexes) {
            const quint32 bytes = kUnitSize * i2u(index);
            m_glueCount--;
            if (quint32(m_unitsStart - m_text) > bytes) {
                m_unitsStart -= bytes;
                return m_unitsStart;
            }
            return nullptr;
        }
    } while (m_freeList[i] == 0);
    void *p = removeNode(i);
    splitBlock(p, i, index);
    return p;
}

void Ppmd8Model::expandTextArea()
{
    quint32 count[kNumIndexes] = {};
    if (m_loUnit != m_hiUnit)
        reinterpret_cast<Node8 *>(m_loUnit)->stamp = 0;
    {
        Node8 *node = reinterpret_cast<Node8 *>(m_unitsStart);
        for (; node->stamp == kEmptyNode; node += node->nu) {
            node->stamp = 0;
            count[u2i(node->nu)]++;
        }
        m_unitsStart = reinterpret_cast<quint8 *>(node);
    }
    for (unsigned i = 0; i < kNumIndexes; ++i) {
        quint32 *next = &m_freeList[i];
        while (count[i] != 0) {
            Node8 *node = at<Node8>(*next);
            while (node->stamp == 0) {
                *next = node->next;
                node = at<Node8>(*next);
                m_stamps[i]--;
                if (--count[i] == 0)
                    break;
            }
            next = &node->next;
        }
    }
}

void Ppmd8Model::restart()
{
    std::memset(m_freeList, 0, sizeof m_freeList);
    std::memset(m_stamps, 0, sizeof m_stamps);
    m_text = m_base + m_alignOffset;
    m_hiUnit = m_text + m_size;
    m_loUnit = m_unitsStart = m_hiUnit - m_size / 8 / kUnitSize * 7 * kUnitSize;
    m_glueCount = 0;

    m_orderFall = m_maxOrder;
    m_runLength = m_initRl = -int(m_maxOrder < 12 ? m_maxOrder : 12) - 1;
    m_prevSuccess = 0;

    m_hiUnit -= kUnitSize;
    m_minContext = m_maxContext = reinterpret_cast<Context8 *>(m_hiUnit);
    m_minContext->suffix = 0;
    m_minContext->numStats = 255;
    m_minContext->flags = 0;
    m_minContext->summFreq = 256 + 1;
    m_foundState = reinterpret_cast<State *>(m_loUnit);
    m_loUnit += kUnitSize * (256 / 2);
    m_minContext->stats = ref(m_foundState);
    for (unsigned i = 0; i < 256; ++i) {
        State *s = &m_foundState[i];
        s->symbol = quint8(i);
        s->freq = 1;
        s->setSuccessor(0);
    }
    for (unsigned i = 0, m = 0; m < 25; ++m) {
        while (m_ns2Indx[i] == m)
            ++i;
        for (unsigned k = 0; k < 8; ++k) {
            const quint16 value = quint16(kBinScale - kInitBinEsc[k] / (i + 1));
            for (unsigned r = 0; r < 64; r += 8)
                m_binSumm[m][k + r] = value;
        }
    }
    for (unsigned i = 0, m = 0; m < 24; ++m) {
        while (m_ns2Indx[i + 3] == m + 3)
            ++i;
        for (unsigned k = 0; k < 32; ++k) {
            See &s = m_see[m][k];
            s.shift = kPeriodBits - 4;
            s.summ = quint16((2 * i + 5) << s.shift);
            s.count = 7;
        }
    }
}

void Ppmd8Model::refresh(Context8 *c, unsigned oldNu, unsigned scale)
{
    unsigned i = c->numStats;
    State *s = static_cast<State *>(shrinkUnits(stats(c), oldNu, (i + 2) >> 1));
    c->stats = ref(s);
    unsigned flags = (c->flags & (0x10 + 0x04 * scale)) + 0x08 * (s->symbol >= 0x40);
    unsigned escFreq = c->summFreq - s->freq;
    unsigned sumFreq = (s->freq = quint8((s->freq + scale) >> scale));
    do {
        escFreq -= (++s)->freq;
        sumFreq += (s->freq = quint8((s->freq + scale) >> scale));
        flags |= 0x08 * (s->symbol >= 0x40);
    } while (--i);
    c->summFreq = quint16(sumFreq + ((escFreq + scale) >> scale));
    c->flags = quint8(flags);
}

quint32 Ppmd8Model::cutOff(Context8 *c, unsigned order)
{
    if (!c->numStats) {
        State *s = c->oneState();
        if (at<quint8>(s->successor()) >= m_unitsStart) {
            if (order < m_maxOrder)
                s->setSuccessor(cutOff(context(s->successor()), order + 1));
            else
                s->setSuccessor(0);
            if (s->successor() || order <= 9)
                return ref(c);
        }
        specialFreeUnit(c);
        return 0;
    }
    const unsigned units = (unsigned(c->numStats) + 2) >> 1;
    c->stats = ref(moveUnitsUp(stats(c), units));
    int i = c->numStats;
    for (State *s = stats(c) + i; s >= stats(c); --s) {
        if (at<quint8>(s->successor()) < m_unitsStart) {
            State *s2 = stats(c) + (i--);
            s->setSuccessor(0);
            std::swap(*s, *s2);
        } else if (order < m_maxOrder) {
            s->setSuccessor(cutOff(context(s->successor()), order + 1));
        } else {
            s->setSuccessor(0);
        }
    }
    if (i != c->numStats && order) {
        c->numStats = quint8(i);
        State *s = stats(c);
        if (i < 0) {
            freeUnits(s, units);
            specialFreeUnit(c);
            return 0;
        }
        if (i == 0) {
            c->flags = quint8((c->flags & 0x10) + 0x08 * (s->symbol >= 0x40));
            *c->oneState() = *s;
            freeUnits(s, units);
            c->oneState()->freq = quint8((unsigned(c->oneState()->freq) + 11) >> 3);
        } else {
            refresh(c, units, c->summFreq > 16 * unsigned(i));
        }
    }
    return ref(c);
}

void Ppmd8Model::restoreModel(Context8 *c1)
{
    m_text = m_base + m_alignOffset;
    Context8 *c;
    for (c = m_maxContext; c != c1; c = suffix(c)) {
        if (--(c->numStats) == 0) {
            State *s = stats(c);
            c->flags = quint8((c->flags & 0x10) + 0x08 * (s->symbol >= 0x40));
            *c->oneState() = *s;
            specialFreeUnit(s);
            c->oneState()->freq = quint8((unsigned(c->oneState()->freq) + 11) >> 3);
        } else {
            refresh(c, (c->numStats + 3u) >> 1, 0);
        }
    }
    for (; c != m_minContext; c = suffix(c)) {
        if (!c->numStats)
            c->oneState()->freq = quint8(c->oneState()->freq - (c->oneState()->freq >> 1));
        else if ((c->summFreq = quint16(c->summFreq + 4)) > 128 + 4 * unsigned(c->numStats))
            refresh(c, (c->numStats + 2u) >> 1, 1);
    }
    if (m_restore == Restart || usedMemory() < (m_size >> 1)) {
        restart();
    } else {
        while (m_maxContext->suffix)
            m_maxContext = suffix(m_maxContext);
        do {
            cutOff(m_maxContext, 0);
            expandTextArea();
        } while (usedMemory() > 3 * (m_size >> 2));
        m_glueCount = 0;
        m_orderFall = m_maxOrder;
    }
}

Context8 *Ppmd8Model::createSuccessors(bool skip, State *s1, Context8 *c)
{
    const quint32 upBranch = m_foundState->successor();
    State *ps[kMaxOrder8 + 1];
    unsigned numPs = 0;
    if (!skip)
        ps[numPs++] = m_foundState;
    while (c->suffix) {
        State *s;
        c = suffix(c);
        if (s1) {
            s = s1;
            s1 = nullptr;
        } else if (c->numStats != 0) {
            for (s = stats(c); s->symbol != m_foundState->symbol; ++s) {
            }
            if (s->freq < kMaxFreq - 9) {
                s->freq++;
                c->summFreq++;
            }
        } else {
            s = c->oneState();
            s->freq = quint8(s->freq + (!suffix(c)->numStats & (s->freq < 24)));
        }
        const quint32 successor = s->successor();
        if (successor != upBranch) {
            c = context(successor);
            if (numPs == 0)
                return c;
            break;
        }
        if (numPs >= kMaxOrder8 + 1)
            return nullptr; // damaged data: deeper than any order
        ps[numPs++] = s;
    }

    State upState;
    upState.symbol = *at<quint8>(upBranch);
    upState.setSuccessor(upBranch + 1);
    const quint8 flags = quint8(0x10 * (m_foundState->symbol >= 0x40) + 0x08 * (upState.symbol >= 0x40));
    if (c->numStats == 0) {
        upState.freq = c->oneState()->freq;
    } else {
        State *s;
        for (s = stats(c); s->symbol != upState.symbol; ++s) {
        }
        const quint32 cf = s->freq - 1u;
        const quint32 s0 = c->summFreq - c->numStats - cf;
        upState.freq = quint8(1 + ((2 * cf <= s0) ? (5 * cf > s0) : ((cf + 2 * s0 - 3) / s0)));
    }
    do {
        Context8 *c1;
        if (m_hiUnit != m_loUnit) {
            m_hiUnit -= kUnitSize;
            c1 = reinterpret_cast<Context8 *>(m_hiUnit);
        } else if (m_freeList[0] != 0) {
            c1 = static_cast<Context8 *>(removeNode(0));
        } else {
            c1 = static_cast<Context8 *>(allocUnitsRare(0));
            if (!c1)
                return nullptr;
        }
        c1->numStats = 0;
        c1->flags = flags;
        *c1->oneState() = upState;
        c1->suffix = ref(c);
        ps[--numPs]->setSuccessor(ref(c1));
        c = c1;
    } while (numPs != 0);
    return c;
}

Context8 *Ppmd8Model::reduceOrder(State *s1, Context8 *c)
{
    State *s = nullptr;
    Context8 *c1 = c;
    const quint32 upBranch = ref(m_text);
    m_foundState->setSuccessor(upBranch);
    m_orderFall++;
    for (;;) {
        if (s1) {
            c = suffix(c);
            s = s1;
            s1 = nullptr;
        } else {
            if (!c->suffix)
                return c;
            c = suffix(c);
            if (c->numStats) {
                if ((s = stats(c))->symbol != m_foundState->symbol)
                    do
                        ++s;
                    while (s->symbol != m_foundState->symbol);
                if (s->freq < kMaxFreq - 9) {
                    s->freq = quint8(s->freq + 2);
                    c->summFreq = quint16(c->summFreq + 2);
                }
            } else {
                s = c->oneState();
                s->freq = quint8(s->freq + (s->freq < 32));
            }
        }
        if (s->successor())
            break;
        s->setSuccessor(upBranch);
        m_orderFall++;
    }
    if (s->successor() <= upBranch) {
        State *s2 = m_foundState;
        m_foundState = s;
        Context8 *successor = createSuccessors(false, nullptr, c);
        s->setSuccessor(successor ? ref(successor) : 0);
        m_foundState = s2;
    }
    if (m_orderFall == 1 && c1 == m_maxContext) {
        m_foundState->setSuccessor(s->successor());
        m_text--;
    }
    if (s->successor() == 0)
        return nullptr;
    return context(s->successor());
}

void Ppmd8Model::updateModel()
{
    quint32 fSuccessor = m_foundState->successor();
    const unsigned fFreq = m_foundState->freq;
    const quint8 fSymbol = m_foundState->symbol;
    State *s = nullptr;
    if (m_foundState->freq < kMaxFreq / 4 && m_minContext->suffix != 0) {
        Context8 *c = suffix(m_minContext);
        if (c->numStats == 0) {
            s = c->oneState();
            if (s->freq < 32)
                s->freq++;
        } else {
            s = stats(c);
            if (s->symbol != m_foundState->symbol) {
                do
                    ++s;
                while (s->symbol != m_foundState->symbol);
                if (s[0].freq >= s[-1].freq) {
                    std::swap(s[0], s[-1]);
                    --s;
                }
            }
            if (s->freq < kMaxFreq - 9) {
                s->freq = quint8(s->freq + 2);
                c->summFreq = quint16(c->summFreq + 2);
            }
        }
    }

    Context8 *c = m_maxContext;
    if (m_orderFall == 0 && fSuccessor) {
        Context8 *cs = createSuccessors(true, s, m_minContext);
        if (!cs) {
            m_foundState->setSuccessor(0);
            restoreModel(c);
        } else {
            m_foundState->setSuccessor(ref(cs));
            m_maxContext = cs;
        }
        return;
    }

    *m_text++ = m_foundState->symbol;
    quint32 successor = ref(m_text);
    if (m_text >= m_unitsStart) {
        restoreModel(c);
        return;
    }
    if (!fSuccessor) {
        Context8 *cs = reduceOrder(s, m_minContext);
        if (!cs) {
            restoreModel(c);
            return;
        }
        fSuccessor = ref(cs);
    } else if (at<quint8>(fSuccessor) < m_unitsStart) {
        Context8 *cs = createSuccessors(false, s, m_minContext);
        if (!cs) {
            restoreModel(c);
            return;
        }
        fSuccessor = ref(cs);
    }
    if (--m_orderFall == 0) {
        successor = fSuccessor;
        m_text -= (m_maxContext != m_minContext);
    }

    const unsigned ns = m_minContext->numStats;
    const unsigned s0 = m_minContext->summFreq - ns - fFreq;
    const quint8 flag = quint8(0x08 * (fSymbol >= 0x40));
    for (; c != m_minContext; c = suffix(c)) {
        const unsigned ns1 = c->numStats;
        if (ns1 != 0) {
            if ((ns1 & 1) != 0) { // the states fill their units: one more
                const unsigned oldNu = (ns1 + 1) >> 1;
                const unsigned i = u2i(oldNu);
                if (i != u2i(oldNu + 1)) {
                    void *p = allocUnits(i + 1);
                    if (!p) {
                        restoreModel(c);
                        return;
                    }
                    void *oldPtr = stats(c);
                    std::memcpy(p, oldPtr, size_t(oldNu) * kUnitSize);
                    insertNode(oldPtr, i);
                    c->stats = ref(p);
                }
            }
            c->summFreq = quint16(c->summFreq + (3 * ns1 + 1 < ns));
        } else {
            State *s2 = static_cast<State *>(allocUnits(0));
            if (!s2) {
                restoreModel(c);
                return;
            }
            *s2 = *c->oneState();
            c->stats = ref(s2);
            if (s2->freq < kMaxFreq / 4 - 1)
                s2->freq = quint8(s2->freq << 1);
            else
                s2->freq = kMaxFreq - 4;
            c->summFreq = quint16(s2->freq + m_initEsc + (ns > 2));
        }
        quint32 cf = 2 * fFreq * (c->summFreq + 6u);
        const quint32 sf = quint32(s0) + c->summFreq;
        if (cf < 6 * sf) {
            cf = 1 + (cf > sf) + (cf >= 4 * sf);
            c->summFreq = quint16(c->summFreq + 4);
        } else {
            cf = 4 + (cf > 9 * sf) + (cf > 12 * sf) + (cf > 15 * sf);
            c->summFreq = quint16(c->summFreq + cf);
        }
        State *s2 = stats(c) + ns1 + 1;
        s2->setSuccessor(successor);
        s2->symbol = fSymbol;
        s2->freq = quint8(cf);
        c->flags |= flag;
        c->numStats = quint8(ns1 + 1);
    }
    m_maxContext = m_minContext = context(fSuccessor);
}

void Ppmd8Model::rescale()
{
    State *firstState = stats(m_minContext);
    State *s = m_foundState;
    if (s != firstState) { // to the front
        const State found = *s;
        do
            s[0] = s[-1];
        while (--s != firstState);
        *s = found;
    }
    unsigned escFreq = m_minContext->summFreq - s->freq;
    s->freq = quint8(s->freq + 4);
    const unsigned adder = m_orderFall != 0;
    s->freq = quint8((s->freq + adder) >> 1);
    unsigned sumFreq = s->freq;

    unsigned i = m_minContext->numStats;
    do {
        escFreq -= (++s)->freq;
        s->freq = quint8((s->freq + adder) >> 1);
        sumFreq += s->freq;
        if (s[0].freq > s[-1].freq) {
            State *s1 = s;
            const State moved = *s1;
            do
                s1[0] = s1[-1];
            while (--s1 != firstState && moved.freq > s1[-1].freq);
            *s1 = moved;
        }
    } while (--i);

    if (s->freq == 0) {
        const unsigned numStats = m_minContext->numStats;
        do
            ++i;
        while ((--s)->freq == 0);
        escFreq += i;
        m_minContext->numStats = quint8(m_minContext->numStats - i);
        if (m_minContext->numStats == 0) {
            State only = *firstState;
            only.freq = quint8((2 * only.freq + escFreq - 1) / escFreq);
            if (only.freq > kMaxFreq / 3)
                only.freq = kMaxFreq / 3;
            insertNode(firstState, u2i((numStats + 2) >> 1));
            m_minContext->flags = quint8((m_minContext->flags & 0x10) + 0x08 * (only.symbol >= 0x40));
            *(m_foundState = m_minContext->oneState()) = only;
            return;
        }
        const unsigned n0 = (numStats + 2) >> 1;
        const unsigned n1 = (m_minContext->numStats + 2u) >> 1;
        if (n0 != n1)
            m_minContext->stats = ref(shrinkUnits(firstState, n0, n1));
        m_minContext->flags &= ~0x08;
        s = stats(m_minContext);
        m_minContext->flags |= quint8(0x08 * (s->symbol >= 0x40));
        i = m_minContext->numStats;
        do
            m_minContext->flags |= quint8(0x08 * ((++s)->symbol >= 0x40));
        while (--i);
    }
    m_minContext->summFreq = quint16(sumFreq + escFreq - (escFreq >> 1));
    m_minContext->flags |= 0x04;
    m_foundState = stats(m_minContext);
}

int Ppmd8Model::decodeSymbol()
{
    qint8 charMask[256];
    if (m_minContext->numStats != 0) {
        State *s = stats(m_minContext);
        const quint32 count = threshold(m_minContext->summFreq);
        quint32 hiCnt = s->freq;
        if (count < hiCnt) {
            decode(0, s->freq);
            m_foundState = s;
            const quint8 symbol = s->symbol;
            update1First();
            return symbol;
        }
        m_prevSuccess = 0;
        unsigned i = m_minContext->numStats;
        do {
            if ((hiCnt += (++s)->freq) > count) {
                decode(hiCnt - s->freq, s->freq);
                m_foundState = s;
                const quint8 symbol = s->symbol;
                update1();
                return symbol;
            }
        } while (--i);
        if (count >= m_minContext->summFreq)
            return -2;
        decode(hiCnt, m_minContext->summFreq - hiCnt);
        std::memset(charMask, -1, sizeof charMask);
        charMask[s->symbol] = 0;
        i = m_minContext->numStats;
        do
            charMask[(--s)->symbol] = 0;
        while (--i);
    } else {
        State *one = m_minContext->oneState();
        quint16 &prob = m_binSumm[m_ns2Indx[one->freq - 1]][m_ns2BsIndx[suffix(m_minContext)->numStats] + m_prevSuccess
                                                              + m_minContext->flags + ((m_runLength >> 26) & 0x20)];
        if (m_code / (m_range >>= 14) < prob) {
            decode(0, prob);
            prob = quint16(prob + (1u << kIntBits) - mean(prob));
            m_foundState = one;
            const quint8 symbol = one->symbol;
            updateBin();
            return symbol;
        }
        decode(prob, (1u << 14) - prob);
        prob = quint16(prob - mean(prob));
        m_initEsc = kExpEscape[prob >> 10];
        std::memset(charMask, -1, sizeof charMask);
        charMask[one->symbol] = 0;
        m_prevSuccess = 0;
    }
    for (;;) {
        State *ps[256];
        const unsigned numMasked = m_minContext->numStats;
        do {
            m_orderFall++;
            if (!m_minContext->suffix)
                return -1;
            m_minContext = suffix(m_minContext);
        } while (m_minContext->numStats == numMasked);
        quint32 hiCnt = 0;
        State *s = stats(m_minContext);
        unsigned i = 0;
        const unsigned num = m_minContext->numStats - numMasked;
        do {
            const int k = charMask[s->symbol];
            hiCnt += s->freq & unsigned(k);
            ps[i] = s++;
            i -= unsigned(k);
        } while (i != num);

        quint32 freqSum = 0;
        See *see = makeEscFreq(numMasked, freqSum);
        freqSum += hiCnt;
        const quint32 count = threshold(freqSum);
        if (count < hiCnt) {
            State **pps = ps;
            for (hiCnt = 0; (hiCnt += (*pps)->freq) <= count; ++pps) {
            }
            s = *pps;
            decode(hiCnt - s->freq, s->freq);
            see->update();
            m_foundState = s;
            const quint8 symbol = s->symbol;
            update2();
            return symbol;
        }
        if (count >= freqSum)
            return -2;
        decode(hiCnt, freqSum - hiCnt);
        see->summ = quint16(see->summ + freqSum);
        do
            charMask[ps[--i]->symbol] = 0;
        while (i != 0);
    }
}

// ---------------------------------------------------------------- decoder

Ppmd8Decoder::Ppmd8Decoder(ByteInput &input, qint64 size)
    : m_in(input)
    , m_size(size)
{
}

Ppmd8Decoder::~Ppmd8Decoder() = default;

bool Ppmd8Decoder::start()
{
    m_started = true;
    const auto damaged = [this] {
        m_error = QCoreApplication::translate("wplus::archives", "The compressed data is damaged.");
        return false;
    };
    const QByteArray head = m_in.read(2);
    if (head.size() < 2 || m_size < 0)
        return damaged();
    const unsigned value = unsigned(le(head, 0, 2));
    const unsigned order = (value & 0xF) + 1;
    const quint32 memory = (((value >> 4) & 0xFF) + 1) << 20;
    const unsigned restore = value >> 12;
    if (order < 2 || restore > 1) { // 2 ("freeze") is not part of revision 1
        m_error = QCoreApplication::translate("wplus::archives", "This PPMd variant is not supported.");
        return false;
    }
    m_model = std::make_unique<Ppmd8Model>(m_in, memory);
    if (!m_model->valid()) {
        m_error = QCoreApplication::translate("wplus::archives", "Not enough memory to unpack (%1 MB).").arg(memory >> 20);
        return false;
    }
    if (!m_model->startDecoding())
        return damaged();
    m_model->init(order, restore);
    return true;
}

qint64 Ppmd8Decoder::read(char *out, qint64 max)
{
    if (!m_error.isEmpty())
        return -1;
    if (!m_started && !start())
        return -1;
    qint64 n = 0;
    while (n < max && m_done < m_size) {
        const int symbol = m_model->decodeSymbol();
        if (symbol < 0 || m_model->overran()) {
            m_error = QCoreApplication::translate("wplus::archives", "The compressed data is damaged.");
            return n > 0 ? n : -1;
        }
        out[n++] = char(symbol);
        ++m_done;
    }
    return n;
}

} // namespace wplus::archives
