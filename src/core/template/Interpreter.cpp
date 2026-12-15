#include "core/StackBudget.h"
#include "core/template/Interpreter.h"

#include "core/template/Parser.h"

#include <QDateTime>
#include <QSet>
#include <QTimeZone>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <unordered_map>

namespace wplus::bt {

namespace {

constexpr int kMaxStructDepth = 256;
constexpr int kMaxCallDepth = 200;
constexpr qint64 kMaxLocalArray = 16 * 1024 * 1024;  // elements
constexpr qint64 kMaxStringBytes = 64 * 1024 * 1024; // a local string
constexpr qint64 kElementNodes = 1024;                // simple arrays: elements shown up to this length
constexpr qint64 kCacheBlock = 64 * 1024;

struct RunError
{
    QString message;
    Place place;
};
struct StopRun // a limit (parts, steps) reached: what was read so far is the result
{
    QString message;
};
struct ExitRun
{
};
struct CancelRun
{
};

struct Value
{
    enum class K : quint8 { Void, Int, Float, Str, Ref, Array };
    K k = K::Void;
    bool u = false;
    qint64 i = 0;
    double f = 0;
    QByteArray s;
    int var = -1;     // Ref: a template variable
    qint64 elem = -1; // Ref: an element of a simple array
    std::shared_ptr<std::vector<Value>> arr; // Array (locals)
    const Type *elemType = nullptr;          // Array: the elements' type

    static Value integer(qint64 v, bool isUnsigned = false)
    {
        Value value;
        value.k = K::Int;
        value.i = v;
        value.u = isUnsigned;
        return value;
    }
    static Value real(double v)
    {
        Value value;
        value.k = K::Float;
        value.f = v;
        return value;
    }
    static Value string(QByteArray v)
    {
        Value value;
        value.k = K::Str;
        value.s = std::move(v);
        return value;
    }
    static Value ref(int var, qint64 elem = -1)
    {
        Value value;
        value.k = K::Ref;
        value.var = var;
        value.elem = elem;
        return value;
    }
};

struct Slot
{
    const Type *type = nullptr;
    Value v;
    Value *alias = nullptr; // by-reference parameters
    const Type *aliasType = nullptr;
    bool isConst = false;
    Value &value() { return alias ? *alias : v; }
    const Type *valueType() const { return alias ? aliasType : type; }
};

struct ByteArrayHash
{
    size_t operator()(const QByteArray &key) const { return qHash(key); }
};
using Scope = std::unordered_map<QByteArray, Slot, ByteArrayHash>;

// A template variable: a value, an array or a struct read from the file.
struct Var
{
    const Type *type = nullptr; // the element type for arrays (resolved, no typedef)
    QByteArray name;
    QByteArray typeName;
    qint64 start = 0;
    qint64 end = 0;
    bool big = false;
    int bits = 0; // bitfields: (unit >> shift) & mask
    int bitShift = 0;
    bool simpleArray = false; // elements computed from start/elemSize
    bool container = false;   // an array whose elements are variables (elems)
    bool dupArray = false;    // a name declared again: the declarations, in order
    qint64 count = 0;
    qint64 elemSize = 0;
    std::vector<int> elems;
    QHash<QByteArray, int> members; // structs
    int parent = -1;
    int node = -1;
    int format = 0; // 0, 16, 10, 8, 2 (format attribute)
};

struct StructFrame
{
    int var = 0;
    int node = -1;
    qint64 start = 0;
    bool isUnion = false;
    qint64 maxEnd = 0;
    int pack = 0;
    int align = 1;
    // bitfields: the open unit
    qint64 unitStart = -1;
    int unitSize = 0;
    int unitBits = 0;
};

enum class Flow { Normal, Break, Continue, Return };

// What a name stands for.
struct Found
{
    Slot *slot = nullptr;
    int var = -1;
    std::optional<qint64> constant;
};

QString text(const QByteArray &bytes)
{
    QString s = QString::fromUtf8(bytes);
    if (s.contains(QChar::ReplacementCharacter))
        s = QString::fromLatin1(bytes);
    return s;
}

QByteArray utf16ToBytes(const QByteArray &raw, bool big)
{
    QString s;
    s.reserve(raw.size() / 2);
    for (qsizetype k = 0; k + 1 < raw.size(); k += 2) {
        const auto lo = static_cast<unsigned char>(raw[k]);
        const auto hi = static_cast<unsigned char>(raw[k + 1]);
        s += QChar(big ? char16_t(lo << 8 | hi) : char16_t(hi << 8 | lo));
    }
    return s.toUtf8();
}

double halfToDouble(quint16 h)
{
    const int sign = h >> 15;
    const int exponent = (h >> 10) & 0x1F;
    const int mantissa = h & 0x3FF;
    double value;
    if (exponent == 0)
        value = std::ldexp(mantissa, -24);
    else if (exponent == 31)
        value = mantissa ? std::numeric_limits<double>::quiet_NaN() : std::numeric_limits<double>::infinity();
    else
        value = std::ldexp(mantissa + 1024, exponent - 25);
    return sign ? -value : value;
}

class Interpreter
{
public:
    Interpreter(const Program &program, qint64 size, const BinaryTemplate::Reader &read, const std::atomic_bool &cancelled,
                const TemplateRunOptions &options)
        : p(program)
        , m_size(size)
        , m_read(read)
        , m_cancelled(cancelled)
        , m_options(options)
    {
    }

    TemplateResult run()
    {
        TemplateResult result;
        m_pos = std::clamp<qint64>(m_options.start, 0, m_size);
        m_big = m_options.bigEndian;
        m_scopes.emplace_back();
        m_frames.push_back(0);
        m_structs.reserve(kMaxStructDepth + 4); // frames are held by reference while structs nest
        Var root;
        root.name = "root";
        m_vars.push_back(root);
        StructFrame frame;
        frame.var = 0;
        frame.start = m_pos;
        m_structs.push_back(frame);
        try {
            if (m_options.type.isEmpty()) {
                for (const StmtP &stmt : p.statements) {
                    if (m_options.lastValue && stmt->kind == StmtKind::Expr) {
                        step();
                        result.last = exported(eval(*stmt->expr));
                        continue;
                    }
                    const Flow flow = exec(*stmt);
                    if (flow == Flow::Return)
                        break;
                }
            } else {
                applyType();
            }
        } catch (const RunError &error) {
            result.error = error.message;
            result.errorFile = error.place.file >= 0 && error.place.file < p.files.size() ? p.files.at(error.place.file) : QString();
            result.errorLine = error.place.line;
        } catch (const StopRun &stop) {
            result.complete = false;
            if (!stop.message.isEmpty())
                result.error = stop.message;
        } catch (const ExitRun &) {
        } catch (const CancelRun &) {
            result.cancelled = true;
            result.complete = false;
        }
        // Structs left open by an error or a stop end where reading stopped.
        for (size_t k = m_structs.size(); k-- > 1;)
            closeStruct(m_structs[k]);
        flushOutput();
        result.output = m_output;
        result.bigEndian = m_big;
        result.nodes = sortedNodes();
        return result;
    }

private:
    // ------------------------------------------------------------ errors and limits

    [[noreturn]] void fail(const QString &message, Place place) const { throw RunError{message, place}; }

    static TemplateValue exported(const Value &v)
    {
        TemplateValue out;
        switch (v.k) {
        case Value::K::Int:
            out.kind = TemplateValue::Kind::Int;
            out.i = v.i;
            out.isUnsigned = v.u;
            break;
        case Value::K::Float:
            out.kind = TemplateValue::Kind::Float;
            out.f = v.f;
            break;
        case Value::K::Str:
            out.kind = TemplateValue::Kind::String;
            out.s = v.s;
            break;
        default:
            break;
        }
        return out;
    }

    void step()
    {
        ++m_steps;
        if (m_steps > m_options.maxSteps)
            throw StopRun{QStringLiteral("The template stopped after %1 steps (an endless loop?).").arg(m_options.maxSteps)};
        if ((m_steps & 1023) == 0 && m_cancelled)
            throw CancelRun{};
    }

    // ------------------------------------------------------------ the file

    QByteArray bytes(qint64 offset, qint64 length)
    {
        if (offset < 0 || length <= 0 || offset >= m_size)
            return {};
        length = std::min(length, m_size - offset);
        if (length > kCacheBlock)
            return m_read(offset, length);
        QByteArray out;
        out.reserve(length);
        while (length > 0) {
            const qint64 index = offset / kCacheBlock;
            const QByteArray &block = cacheBlock(index);
            const qint64 inBlock = offset - index * kCacheBlock;
            const qint64 n = std::min(length, qint64(block.size()) - inBlock);
            if (n <= 0)
                break;
            out.append(block.constData() + inBlock, n);
            offset += n;
            length -= n;
        }
        return out;
    }

    const QByteArray &cacheBlock(qint64 index)
    {
        ++m_cacheClock;
        for (CacheEntry &entry : m_cache)
            if (entry.index == index) {
                entry.used = m_cacheClock;
                return entry.data;
            }
        if (m_cache.size() < 16) {
            m_cache.push_back({index, m_read(index * kCacheBlock, kCacheBlock), m_cacheClock});
            return m_cache.back().data;
        }
        CacheEntry *oldest = &m_cache.front();
        for (CacheEntry &entry : m_cache)
            if (entry.used < oldest->used)
                oldest = &entry;
        *oldest = {index, m_read(index * kCacheBlock, kCacheBlock), m_cacheClock};
        return oldest->data;
    }

    quint64 unsignedAt(qint64 offset, int size, bool big)
    {
        const QByteArray data = bytes(offset, size);
        quint64 value = 0;
        for (int k = 0; k < size; ++k) {
            const quint64 byte = k < data.size() ? static_cast<unsigned char>(data[k]) : 0;
            if (big)
                value = (value << 8) | byte;
            else
                value |= byte << (8 * k);
        }
        return value;
    }

    void checkEnd(qint64 end, Place place) const
    {
        if (end > m_size)
            fail(QStringLiteral("The template reads past the end of the file (to offset %1, the file has %2 bytes).")
                     .arg(end)
                     .arg(m_size),
                 place);
    }

    // ------------------------------------------------------------ types

    static bool isSimple(const Type *type)
    {
        if (!type)
            return false;
        switch (type->kind) {
        case TypeKind::Int:
        case TypeKind::Float:
        case TypeKind::Pointer:
        case TypeKind::Special:
        case TypeKind::Enum: return true;
        default: return false;
        }
    }

    int simpleSize(const Type *type) const
    {
        switch (type->kind) {
        case TypeKind::Pointer: return m_options.pointerSize;
        case TypeKind::Enum: return simpleSize(resolve(type->base).base);
        default: return type->size;
        }
    }

    // The integer type behind enums.
    static const Type *numberType(const Type *type)
    {
        int guard = 0;
        while (type && type->kind == TypeKind::Enum && ++guard < 16)
            type = resolve(type->base).base;
        return type;
    }

    int alignOf(const Type *type, int depth = 0) const
    {
        if (!type || depth > 32)
            return 1;
        switch (type->kind) {
        case TypeKind::Int:
        case TypeKind::Float:
        case TypeKind::Special:
        case TypeKind::Pointer:
        case TypeKind::Enum: return std::max(1, simpleSize(type));
        case TypeKind::Struct:
        case TypeKind::Union: {
            int align = 1;
            if (type->body)
                for (const StmtP &stmt : type->body->stmts)
                    if (stmt->kind == StmtKind::Decl && !stmt->local)
                        for (const Declarator &d : stmt->decls)
                            align = std::max(align, d.pointers ? m_options.pointerSize : alignOf(resolve(stmt->type).base, depth + 1));
            return type->pack > 0 ? std::min(align, type->pack) : align;
        }
        default: return 1;
        }
    }

    // ------------------------------------------------------------ nodes

    int addNode(const QByteArray &name, const QString &type, const QByteArray &typeName, qint64 start, qint64 end,
                bool field, int parent)
    {
        if (m_nodes.size() >= m_options.maxNodes)
            throw StopRun{};
        TemplateNode node;
        node.name = QString::fromUtf8(name);
        node.type = type;
        node.typeName = QString::fromUtf8(typeName);
        node.start = start;
        node.end = end;
        node.field = field;
        node.parent = parent;
        m_nodes.push_back(std::move(node));
        return int(m_nodes.size()) - 1;
    }

    std::vector<TemplateNode> sortedNodes()
    {
        std::vector<int> depth(m_nodes.size(), 0);
        for (size_t k = 0; k < m_nodes.size(); ++k)
            depth[k] = m_nodes[k].parent >= 0 ? depth[size_t(m_nodes[k].parent)] + 1 : 0;
        std::vector<int> order(m_nodes.size());
        for (size_t k = 0; k < order.size(); ++k)
            order[k] = int(k);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            if (m_nodes[size_t(a)].start != m_nodes[size_t(b)].start)
                return m_nodes[size_t(a)].start < m_nodes[size_t(b)].start;
            return depth[size_t(a)] < depth[size_t(b)];
        });
        std::vector<int> position(m_nodes.size());
        for (size_t k = 0; k < order.size(); ++k)
            position[size_t(order[k])] = int(k);
        std::vector<TemplateNode> sorted;
        sorted.reserve(m_nodes.size());
        for (const int index : order) {
            TemplateNode node = std::move(m_nodes[size_t(index)]);
            if (node.parent >= 0)
                node.parent = position[size_t(node.parent)];
            sorted.push_back(std::move(node));
        }
        return sorted;
    }

    QString fieldType(const Type *type, bool big) const
    {
        const Type *number = numberType(type);
        if (!number)
            return {};
        switch (number->kind) {
        case TypeKind::Int: {
            QString name = (number->isSigned ? QStringLiteral("Int") : QStringLiteral("UInt")) + QString::number(number->size * 8);
            if (number->size > 1)
                name += big ? QStringLiteral(" BE") : QStringLiteral(" LE");
            return name;
        }
        case TypeKind::Float: return QStringLiteral("Float%1 %2").arg(number->size * 8).arg(big ? QStringLiteral("BE") : QStringLiteral("LE"));
        case TypeKind::Pointer:
            return QStringLiteral("UInt%1 %2").arg(m_options.pointerSize * 8).arg(big ? QStringLiteral("BE") : QStringLiteral("LE"));
        case TypeKind::Special: return QString::fromLatin1(number->name);
        case TypeKind::String: return QStringLiteral("string");
        case TypeKind::WString: return QStringLiteral("wstring");
        default: return QString::fromLatin1(number->name);
        }
    }

    static QString numberText(qint64 value, bool isUnsigned, int size, int format)
    {
        const quint64 bits = size >= 8 ? quint64(value) : quint64(value) & ((quint64(1) << (8 * size)) - 1);
        switch (format) {
        case 16: return QStringLiteral("0x") + QString::number(bits, 16).toUpper();
        case 8: return QStringLiteral("0") + QString::number(bits, 8);
        case 2: return QStringLiteral("0b") + QString::number(bits, 2);
        case 10: return isUnsigned ? QString::number(quint64(value)) : QString::number(value);
        default:
            if (!isUnsigned)
                return QString::number(value);
            if (quint64(value) < 10)
                return QString::number(quint64(value));
            return QStringLiteral("%1 (0x%2)").arg(quint64(value)).arg(QString::number(quint64(value), 16).toUpper());
        }
    }

    static QString dateText(Special special, const Value &v)
    {
        switch (special) {
        case Special::DosDate: {
            const int d = int(v.i & 0xFFFF);
            return QStringLiteral("%1-%2-%3").arg(1980 + (d >> 9)).arg((d >> 5) & 15, 2, 10, QLatin1Char('0')).arg(d & 31, 2, 10, QLatin1Char('0'));
        }
        case Special::DosTime: {
            const int t = int(v.i & 0xFFFF);
            return QStringLiteral("%1:%2:%3").arg(t >> 11, 2, 10, QLatin1Char('0')).arg((t >> 5) & 63, 2, 10, QLatin1Char('0')).arg((t & 31) * 2, 2, 10, QLatin1Char('0'));
        }
        case Special::FileTime: {
            const quint64 ticks = quint64(v.i);
            if (ticks == 0)
                return QStringLiteral("0");
            const qint64 ms = qint64(ticks / 10000) - 11644473600000LL;
            return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC).toString(QStringLiteral("yyyy-MM-dd hh:mm:ss"));
        }
        case Special::OleTime: {
            const double days = v.k == Value::K::Float ? v.f : double(v.i);
            const qint64 ms = qint64(std::llround((days - 25569.0) * 86400000.0));
            return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC).toString(QStringLiteral("yyyy-MM-dd hh:mm:ss"));
        }
        case Special::TimeT:
        case Special::Time64T:
            return QDateTime::fromSecsSinceEpoch(v.i, QTimeZone::UTC).toString(QStringLiteral("yyyy-MM-dd hh:mm:ss"));
        default: return QString::number(v.i);
        }
    }

    // The value of a simple variable or element as shown.
    QString valueText(const Type *type, const Value &v, int format) const
    {
        if (v.k == Value::K::Str)
            return shortText(text(v.s));
        if (v.k == Value::K::Float)
            return QString::number(v.f, 'g', type && type->size == 4 ? 9 : 17);
        if (!type)
            return QString::number(v.i);
        if (type->kind == TypeKind::Special)
            return dateText(type->special, v);
        if (type->kind == TypeKind::Enum) {
            for (const auto &[name, value] : type->enumerators)
                if (value == v.i)
                    return QStringLiteral("%1 (%2)").arg(QString::fromUtf8(name)).arg(v.i);
            return numberText(v.i, v.u, simpleSize(type), format);
        }
        if (type->kind == TypeKind::Pointer)
            return numberText(v.i, true, m_options.pointerSize, format ? format : 16);
        if (type->isChar && format == 0 && type->size == 1) {
            const int c = int(v.i & 0xFF);
            if (c >= 0x20 && c < 0x7F)
                return QStringLiteral("%1 '%2'").arg(v.i).arg(QChar(c));
            return QString::number(v.i);
        }
        if (type->isBool && format == 0)
            return v.i ? QStringLiteral("true") : QStringLiteral("false");
        return numberText(v.i, v.u, type->size, format);
    }

    static QString shortText(QString s)
    {
        if (s.size() > 200)
            s = s.left(200) + QChar(0x2026);
        return s;
    }

    QString arrayText(int var)
    {
        const Var &v = m_vars[size_t(var)];
        if (v.type->isText) {
            const Value s = load(var);
            return shortText(text(s.s));
        }
        if (v.elemSize == 1) {
            const QByteArray data = bytes(v.start, std::min<qint64>(v.count, 16));
            QString hex = QString::fromLatin1(data.toHex(' ').toUpper());
            if (v.count > 16)
                hex += QStringLiteral(" ") + QChar(0x2026);
            return hex;
        }
        QStringList parts;
        for (qint64 k = 0; k < std::min<qint64>(v.count, 8); ++k)
            parts << valueText(v.type, load(var, k), v.format);
        QString joined = parts.join(QStringLiteral(", "));
        if (v.count > 8)
            joined += QStringLiteral(", ") + QChar(0x2026);
        return joined;
    }

    // ------------------------------------------------------------ template variables

    // `name` declared in the struct `owner`; a name declared again makes an array of them.
    void addMember(int owner, const QByteArray &name, int var)
    {
        const auto found = m_vars[size_t(owner)].members.constFind(name);
        if (found == m_vars[size_t(owner)].members.constEnd()) {
            m_vars[size_t(owner)].members.insert(name, var);
            return;
        }
        int dup = *found;
        if (!m_vars[size_t(dup)].dupArray) {
            const int first = dup;
            Var list;
            list.dupArray = true;
            list.name = name;
            list.type = m_vars[size_t(first)].type;
            list.typeName = m_vars[size_t(first)].typeName;
            list.start = m_vars[size_t(first)].start;
            list.parent = owner;
            list.elems.push_back(first);
            m_vars.push_back(std::move(list));
            dup = int(m_vars.size()) - 1;
            m_vars[size_t(owner)].members.insert(name, dup);
            if (m_vars[size_t(first)].node >= 0)
                m_nodes[size_t(m_vars[size_t(first)].node)].name = QString::fromUtf8(name) + QStringLiteral("[0]");
        }
        Var &list = m_vars[size_t(dup)];
        list.elems.push_back(var);
        list.end = m_vars[size_t(var)].end;
        if (m_vars[size_t(var)].node >= 0)
            m_nodes[size_t(m_vars[size_t(var)].node)].name = QString::fromUtf8(name) + QStringLiteral("[%1]").arg(list.elems.size() - 1);
    }

    int newVar(Var var)
    {
        if (m_vars.size() >= m_options.maxNodes * 2)
            throw StopRun{};
        m_vars.push_back(std::move(var));
        return int(m_vars.size()) - 1;
    }

    struct Attrs
    {
        std::vector<const Attr *> list;
        const Attr *find(const char *name) const
        {
            for (const Attr *attr : list)
                if (attr->name == name)
                    return attr;
            return nullptr;
        }
    };

    int formatOf(const Attrs &attrs) const
    {
        if (const Attr *attr = attrs.find("format"); attr && attr->value && attr->value->kind == ExprKind::Name) {
            const QByteArray &f = attr->value->name;
            if (f == "hex")
                return 16;
            if (f == "decimal")
                return 10;
            if (f == "octal")
                return 8;
            if (f == "binary")
                return 2;
        }
        return m_defaultFormat;
    }

    void declareVars(const Stmt &stmt)
    {
        for (const Declarator &d : stmt.decls)
            declareVar(stmt, d);
    }

    void declareVar(const Stmt &stmt, const Declarator &d)
    {
        step();
        if (m_attributeDepth > 0)
            fail(QStringLiteral("%1: a read, comment or name function cannot declare template variables.").arg(QString::fromUtf8(d.name)), d.place);
        StructFrame &frame = m_structs.back();
        const ResolvedType r = resolve(stmt.type);
        const Type *base = d.pointers > 0 ? p.pointerType : r.base;
        if (!base || base->kind == TypeKind::Void)
            fail(QStringLiteral("%1 has no type that can be read.").arg(QString::fromUtf8(d.name)), d.place);
        QByteArray typeName = r.name;
        if (d.pointers > 0)
            typeName += QByteArray(d.pointers, '*');
        std::vector<qint64> dims;
        for (const ExprP &dim : d.dims) {
            if (!dim)
                fail(QStringLiteral("The array %1 needs a length.").arg(QString::fromUtf8(d.name)), d.place);
            dims.push_back(toInt(eval(*dim), dim->place));
        }
        if (d.pointers == 0)
            for (const Expr *dim : r.dims)
                dims.push_back(toInt(eval(*dim), dim->place));
        Attrs attrs;
        for (const Attr &attr : d.attrs)
            attrs.list.push_back(&attr);
        if (d.pointers == 0)
            for (const Attr *attr : r.attrs)
                attrs.list.push_back(attr);
        bool hidden = false;
        if (const Attr *attr = attrs.find("hidden"); attr && attr->value)
            hidden = truthy(eval(*attr->value), attr->value->place);

        if (d.bits) {
            declareBitfield(base, d, typeName, attrs, hidden);
            return;
        }
        frame.unitSize = 0;
        frame.unitStart = -1;
        if (frame.isUnion)
            m_pos = frame.start;
        if (m_options.alignFields && m_structs.size() > 1) {
            int align = d.pointers > 0 ? m_options.pointerSize : alignOf(base);
            if (frame.pack > 0)
                align = std::min(align, frame.pack);
            frame.align = std::max(frame.align, align);
            const qint64 offset = m_pos - frame.start;
            if (align > 1 && offset % align)
                m_pos += align - offset % align;
        }
        std::vector<Value> args;
        for (const ExprP &arg : d.args)
            args.push_back(reference(*arg));
        const int parentNode = frame.node;
        const int owner = frame.var;
        const int var = makeVar(base, dims, 0, d.name, typeName, attrs, args, d.hasArgs, hidden, parentNode, owner, d.place);
        addMember(owner, d.name, var);
        StructFrame &after = m_structs.back();
        after.maxEnd = std::max(after.maxEnd, m_vars[size_t(var)].end);
        applyAttributes(var, attrs);
    }

    void declareBitfield(const Type *base, const Declarator &d, const QByteArray &typeName, const Attrs &attrs, bool hidden)
    {
        StructFrame &frame = m_structs.back();
        const Type *number = numberType(base);
        if (!number || number->kind != TypeKind::Int)
            fail(QStringLiteral("The bitfield %1 needs an integer type.").arg(QString::fromUtf8(d.name)), d.place);
        const qint64 bits = toInt(eval(*d.bits), d.bits->place);
        const int size = number->size;
        if (bits < 0 || bits > size * 8)
            fail(QStringLiteral("The bitfield %1 has %2 bits; its type has %3.").arg(QString::fromUtf8(d.name)).arg(bits).arg(size * 8), d.place);
        if (bits == 0) {
            frame.unitSize = 0;
            frame.unitStart = -1;
            return;
        }
        if (frame.unitStart < 0 || frame.unitSize != size || frame.unitBits + bits > size * 8 || frame.isUnion) {
            if (frame.isUnion)
                m_pos = frame.start;
            checkEnd(m_pos + size, d.place);
            frame.unitStart = m_pos;
            frame.unitSize = size;
            frame.unitBits = 0;
            m_pos += size;
        }
        const bool leftToRight = m_bitOrder == 0 ? m_big : m_bitOrder > 0;
        const int shift = leftToRight ? size * 8 - frame.unitBits - int(bits) : frame.unitBits;
        frame.unitBits += int(bits);
        Var var;
        var.type = base;
        var.name = d.name;
        var.typeName = typeName;
        var.start = frame.unitStart;
        var.end = frame.unitStart + size;
        var.big = m_big;
        var.bits = int(bits);
        var.bitShift = shift;
        var.parent = frame.var;
        var.format = formatOf(attrs);
        const int parentNode = frame.node;
        const int owner = frame.var;
        const qint64 start = var.start;
        const qint64 end = var.end;
        const int index = newVar(std::move(var));
        if (!hidden) {
            const int node = addNode(d.name, QStringLiteral("Bits %1").arg(bits), typeName, start, end, true, parentNode);
            m_vars[size_t(index)].node = node;
            m_nodes[size_t(node)].value = valueText(base, load(index), m_vars[size_t(index)].format);
        }
        addMember(owner, d.name, index);
        m_structs.back().maxEnd = std::max(m_structs.back().maxEnd, end);
        applyAttributes(index, attrs);
    }

    int makeVar(const Type *base, const std::vector<qint64> &dims, size_t dim, const QByteArray &name, const QByteArray &typeName,
                const Attrs &attrs, const std::vector<Value> &args, bool hasArgs, bool hidden, int parentNode, int owner, Place place)
    {
        const qint64 start = m_pos;
        if (dim < dims.size()) {
            const qint64 n = dims[dim];
            if (n < 0)
                fail(QStringLiteral("The array %1 has a negative length (%2).").arg(QString::fromUtf8(name)).arg(n), place);
            QByteArray arrayType = typeName;
            for (size_t k = dim; k < dims.size(); ++k)
                arrayType += '[' + QByteArray::number(dims[k]) + ']';
            if (dim + 1 == dims.size() && isSimple(base)) {
                const qint64 elemSize = simpleSize(base);
                if (elemSize > 0 && n > (m_size - start) / elemSize)
                    checkEnd(m_size + 1, place);
                const qint64 end = start + n * elemSize;
                checkEnd(end, place);
                Var var;
                var.type = base;
                var.name = name;
                var.typeName = arrayType;
                var.start = start;
                var.end = end;
                var.big = m_big;
                var.simpleArray = true;
                var.count = n;
                var.elemSize = elemSize;
                var.parent = owner;
                var.format = formatOf(attrs);
                const int index = newVar(std::move(var));
                m_pos = end;
                if (!hidden && n > 0) {
                    const QString elemType = fieldType(base, m_big);
                    const bool text = base->isText;
                    const int node = addNode(name, text ? QStringLiteral("%1[%2]").arg(base->isWide ? QStringLiteral("wchar_t") : QStringLiteral("char")).arg(n)
                                                        : QStringLiteral("%1[%2]").arg(elemType).arg(n),
                                             arrayType, start, end, true, parentNode);
                    m_vars[size_t(index)].node = node;
                    m_nodes[size_t(node)].value = arrayText(index);
                    if (!text && elemSize > 1 && n <= kElementNodes && n > 1) { // bytes: the hex column shows them
                        m_nodes[size_t(node)].field = false; // a section holding the elements
                        for (qint64 k = 0; k < n; ++k) {
                            const int child = addNode(name + '[' + QByteArray::number(k) + ']', elemType, typeName,
                                                      start + k * elemSize, start + (k + 1) * elemSize, true, node);
                            m_nodes[size_t(child)].value = valueText(base, load(index, k), m_vars[size_t(index)].format);
                        }
                    }
                }
                return index;
            }
            Var var;
            var.type = base;
            var.name = name;
            var.typeName = arrayType;
            var.start = start;
            var.end = start;
            var.big = m_big;
            var.container = true;
            var.count = n;
            var.parent = owner;
            const int index = newVar(std::move(var));
            int node = -1;
            if (!hidden && n > 0) {
                node = addNode(name, QString::fromUtf8(arrayType), arrayType, start, start, false, parentNode);
                m_vars[size_t(index)].node = node;
            }
            qint64 end = start;
            for (qint64 k = 0; k < n; ++k) {
                step();
                const int element = makeVar(base, dims, dim + 1, name + '[' + QByteArray::number(k) + ']', typeName, attrs, args,
                                            hasArgs, hidden, node >= 0 ? node : parentNode, owner, place);
                m_vars[size_t(index)].elems.push_back(element);
                end = std::max(end, m_vars[size_t(element)].end);
            }
            m_vars[size_t(index)].end = end;
            if (node >= 0)
                m_nodes[size_t(node)].end = end;
            return index;
        }

        Var var;
        var.type = base;
        var.name = name;
        var.typeName = typeName;
        var.start = start;
        var.big = m_big;
        var.parent = owner;
        var.format = formatOf(attrs);
        switch (base->kind) {
        case TypeKind::Int:
        case TypeKind::Float:
        case TypeKind::Pointer:
        case TypeKind::Special:
        case TypeKind::Enum: {
            const int size = simpleSize(base);
            checkEnd(start + size, place);
            var.end = start + size;
            m_pos = var.end;
            const int index = newVar(std::move(var));
            if (!hidden) {
                const int node = addNode(name, fieldType(base, m_big), typeName, start, start + size, true, parentNode);
                m_vars[size_t(index)].node = node;
                m_nodes[size_t(node)].value = valueText(base, load(index), m_vars[size_t(index)].format);
            }
            return index;
        }
        case TypeKind::String:
        case TypeKind::WString: {
            const int unit = base->kind == TypeKind::WString ? 2 : 1;
            const qint64 end = terminator(start, unit, place);
            var.end = end;
            m_pos = end;
            const int index = newVar(std::move(var));
            if (!hidden) {
                const int node = addNode(name, fieldType(base, m_big), typeName, start, end, true, parentNode);
                m_vars[size_t(index)].node = node;
                m_nodes[size_t(node)].value = shortText(text(load(index).s));
            }
            return index;
        }
        case TypeKind::Struct:
        case TypeKind::Union:
            return structVar(std::move(var), args, hasArgs, hidden, parentNode, place);
        default: fail(QStringLiteral("%1 has no type that can be read.").arg(QString::fromUtf8(name)), place);
        }
    }

    // The end of a NUL-terminated string at `start` (after the NUL; the file's end without one).
    qint64 terminator(qint64 start, int unit, Place place)
    {
        checkEnd(start + unit, place);
        qint64 pos = start;
        while (pos < m_size) {
            step();
            const QByteArray chunk = bytes(pos, 4096);
            if (chunk.isEmpty())
                break;
            for (qsizetype k = 0; k + unit <= chunk.size(); k += unit) {
                if (chunk[k] == 0 && (unit == 1 || chunk[k + 1] == 0))
                    return pos + k + unit;
            }
            pos += (chunk.size() / unit) * unit;
            if (chunk.size() < unit)
                break;
        }
        return m_size;
    }

    int structVar(Var var, const std::vector<Value> &args, bool hasArgs, bool hidden, int parentNode, Place place)
    {
        const Type *type = var.type;
        if (!type->body)
            fail(QStringLiteral("struct %1 is declared but not defined.").arg(QString::fromUtf8(type->name)), place);
        if (m_structs.size() > kMaxStructDepth)
            fail(QStringLiteral("Structs nest deeper than %1 levels.").arg(kMaxStructDepth), place);
        if (args.size() != type->params.size())
            fail(QStringLiteral("%1 needs %2 arguments, not %3.").arg(QString::fromUtf8(type->name)).arg(type->params.size()).arg(args.size()), place);
        Q_UNUSED(hasArgs);
        const qint64 start = var.start;
        const QByteArray name = var.name;
        const QByteArray typeName = var.typeName;
        var.end = start;
        const int index = newVar(std::move(var));
        int node = -1;
        if (!hidden) {
            node = addNode(name, QStringLiteral("struct"), typeName, start, start, false, parentNode);
            m_vars[size_t(index)].node = node;
        }
        StructFrame frame;
        frame.var = index;
        frame.node = node >= 0 ? node : parentNode;
        frame.start = start;
        frame.maxEnd = start;
        frame.isUnion = type->kind == TypeKind::Union;
        frame.pack = type->pack;
        m_structs.push_back(frame);
        m_scopes.emplace_back();
        for (size_t k = 0; k < args.size(); ++k)
            bindParam(type->params[k], args[k], nullptr, place);
        m_this.push_back(index);
        for (const StmtP &stmt : type->body->stmts) {
            const Flow flow = exec(*stmt);
            if (flow == Flow::Return)
                break;
        }
        m_this.pop_back();
        m_scopes.pop_back();
        closeStruct(m_structs.back());
        m_structs.pop_back();
        StructFrame &outer = m_structs.back();
        outer.maxEnd = std::max(outer.maxEnd, m_vars[size_t(index)].end);
        return index;
    }

    void closeStruct(const StructFrame &frame)
    {
        qint64 end = frame.isUnion ? frame.maxEnd : std::max(m_pos, frame.maxEnd);
        if (frame.isUnion)
            m_pos = end;
        if (m_options.alignFields && frame.align > 1) {
            const qint64 size = end - frame.start;
            if (size % frame.align) {
                end += frame.align - size % frame.align;
                m_pos = std::max(m_pos, end);
            }
            if (m_structs.size() > 1) {
                StructFrame &outer = m_structs[m_structs.size() - 2];
                outer.align = std::max(outer.align, frame.align);
            }
        }
        Var &var = m_vars[size_t(frame.var)];
        var.end = std::max(end, frame.start);
        if (var.node >= 0)
            m_nodes[size_t(var.node)].end = var.end;
    }

    void applyType()
    {
        // The template's settings and global variables, not its declarations of the file.
        for (const StmtP &stmt : p.statements) {
            if (stmt->kind == StmtKind::Decl && stmt->local)
                exec(*stmt);
            else if (stmt->kind == StmtKind::Expr && stmt->expr->kind == ExprKind::Call) {
                static const QSet<QByteArray> settings = {"LittleEndian", "BigEndian", "BitfieldLeftToRight",
                                                          "BitfieldRightToLeft", "DisplayFormatHex", "DisplayFormatDecimal",
                                                          "DisplayFormatOctal", "DisplayFormatBinary"};
                if (settings.contains(stmt->expr->name))
                    exec(*stmt);
            }
        }
        const QByteArray name = m_options.type.toUtf8();
        const Type *type = p.typeNames.value(name);
        if (!type)
            type = p.tags.value(name);
        if (!type)
            fail(QStringLiteral("The type %1 is not in the template.").arg(m_options.type), {0, 0});
        Stmt stmt;
        stmt.kind = StmtKind::Decl;
        stmt.type = type;
        Declarator d;
        d.name = name;
        declareVar(stmt, d);
    }

    // ------------------------------------------------------------ loading values

    Value load(int index, qint64 elem = -1)
    {
        const Var &v = m_vars[size_t(index)];
        if (v.dupArray)
            return load(v.elems.back());
        if (v.simpleArray) {
            if (elem >= 0)
                return scalar(v.type, v.start + elem * v.elemSize, v.big);
            if (v.type->isText) {
                const QByteArray raw = bytes(v.start, v.end - v.start);
                if (v.type->isWide) {
                    QByteArray s = utf16ToBytes(raw, v.big);
                    const qsizetype nul = s.indexOf('\0');
                    return Value::string(nul >= 0 ? s.left(nul) : s);
                }
                const qsizetype nul = raw.indexOf('\0');
                return Value::string(nul >= 0 ? raw.left(nul) : raw);
            }
            return Value::ref(index);
        }
        if (v.container)
            return Value::ref(index);
        switch (v.type->kind) {
        case TypeKind::String: {
            QByteArray raw = bytes(v.start, v.end - v.start);
            if (raw.endsWith('\0'))
                raw.chop(1);
            return Value::string(raw);
        }
        case TypeKind::WString: {
            QByteArray raw = bytes(v.start, v.end - v.start);
            if (raw.endsWith(QByteArray(2, '\0')))
                raw.chop(2);
            return Value::string(utf16ToBytes(raw, v.big));
        }
        case TypeKind::Struct:
        case TypeKind::Union: return Value::ref(index);
        default: break;
        }
        if (v.bits > 0) {
            const Type *number = numberType(v.type);
            const quint64 unit = unsignedAt(v.start, number->size, v.big);
            const quint64 mask = v.bits >= 64 ? ~quint64(0) : (quint64(1) << v.bits) - 1;
            quint64 value = (unit >> v.bitShift) & mask;
            if (number->isSigned && v.bits < 64 && (value >> (v.bits - 1)) & 1)
                value |= ~mask;
            return Value::integer(qint64(value), !number->isSigned);
        }
        return scalar(v.type, v.start, v.big);
    }

    Value scalar(const Type *type, qint64 offset, bool big)
    {
        const Type *number = numberType(type);
        switch (number->kind) {
        case TypeKind::Float: {
            const quint64 raw = unsignedAt(offset, number->size, big);
            if (number->size == 4) {
                float f;
                const quint32 bits = quint32(raw);
                std::memcpy(&f, &bits, 4);
                return Value::real(f);
            }
            if (number->size == 2)
                return Value::real(halfToDouble(quint16(raw)));
            double d;
            std::memcpy(&d, &raw, 8);
            return Value::real(d);
        }
        case TypeKind::Pointer: return Value::integer(qint64(unsignedAt(offset, m_options.pointerSize, big)), true);
        case TypeKind::Special:
            if (number->special == Special::OleTime) {
                const quint64 raw = unsignedAt(offset, 8, big);
                double d;
                std::memcpy(&d, &raw, 8);
                return Value::real(d);
            }
            if (number->special == Special::TimeT)
                return Value::integer(qint32(unsignedAt(offset, 4, big)));
            return Value::integer(qint64(unsignedAt(offset, number->size, big)), true);
        default: {
            const quint64 raw = unsignedAt(offset, number->size, big);
            if (number->isSigned && number->size < 8) {
                const int shift = 64 - 8 * number->size;
                return Value::integer(qint64(raw << shift) >> shift);
            }
            return Value::integer(qint64(raw), !number->isSigned);
        }
        }
    }

    // A Ref is loaded; structs and arrays stay references.
    Value loaded(Value v)
    {
        if (v.k == Value::K::Ref)
            return load(v.var, v.elem);
        return v;
    }

    qint64 toInt(Value v, Place place)
    {
        v = loaded(std::move(v));
        switch (v.k) {
        case Value::K::Int: return v.i;
        case Value::K::Float: return std::isfinite(v.f) ? qint64(v.f) : 0;
        case Value::K::Str:
            if (v.s.size() == 1)
                return static_cast<signed char>(v.s[0]);
            fail(QStringLiteral("A string is not a number."), place);
        case Value::K::Ref: fail(QStringLiteral("%1 is a struct or an array, not a number.").arg(QString::fromUtf8(m_vars[size_t(v.var)].name)), place);
        default: fail(QStringLiteral("This has no value."), place);
        }
    }

    double toDouble(Value v, Place place)
    {
        v = loaded(std::move(v));
        if (v.k == Value::K::Float)
            return v.f;
        if (v.k == Value::K::Int)
            return v.u ? double(quint64(v.i)) : double(v.i);
        return double(toInt(std::move(v), place));
    }

    QByteArray toStr(Value v, Place place)
    {
        v = loaded(std::move(v));
        switch (v.k) {
        case Value::K::Str: return v.s;
        case Value::K::Int: return v.i == 0 ? QByteArray() : QByteArray(1, char(v.i));
        case Value::K::Array: {
            QByteArray s; // a local char array
            for (const Value &e : *v.arr) {
                if (e.k != Value::K::Int || e.i == 0)
                    break;
                s += char(e.i);
            }
            return s;
        }
        case Value::K::Ref: fail(QStringLiteral("%1 is a struct or an array, not a string.").arg(QString::fromUtf8(m_vars[size_t(v.var)].name)), place);
        default: fail(QStringLiteral("This has no value."), place);
        }
    }

    bool truthy(Value v, Place place)
    {
        v = loaded(std::move(v));
        switch (v.k) {
        case Value::K::Int: return v.i != 0;
        case Value::K::Float: return v.f != 0;
        case Value::K::Str: return !v.s.isEmpty();
        case Value::K::Ref:
        case Value::K::Array: return true;
        default: fail(QStringLiteral("This has no value."), place);
        }
    }

    // `value` as a value of `type` (a local variable's or a parameter's).
    Value convert(const Type *type, Value value, Place place)
    {
        const ResolvedType r = resolve(type);
        const Type *base = r.base;
        if (!base)
            return value;
        switch (base->kind) {
        case TypeKind::Void: return {};
        case TypeKind::Int:
        case TypeKind::Enum:
        case TypeKind::Pointer:
        case TypeKind::Special: {
            const Type *number = numberType(base);
            if (number->kind == TypeKind::Special && number->special == Special::OleTime)
                return Value::real(toDouble(std::move(value), place));
            const int size = number->kind == TypeKind::Pointer ? m_options.pointerSize : number->size;
            const qint64 i = toInt(std::move(value), place);
            if (number->isBool)
                return Value::integer(i != 0, true);
            if (size >= 8)
                return Value::integer(i, !number->isSigned);
            const int shift = 64 - 8 * size;
            return number->isSigned ? Value::integer(qint64(quint64(i) << shift) >> shift)
                                    : Value::integer(qint64((quint64(i) << shift) >> shift), true);
        }
        case TypeKind::Float: {
            const double d = toDouble(std::move(value), place);
            return Value::real(base->size == 4 ? double(float(d)) : d);
        }
        case TypeKind::String:
        case TypeKind::WString: return Value::string(toStr(std::move(value), place));
        case TypeKind::Struct:
        case TypeKind::Union:
            if (value.k != Value::K::Ref)
                fail(QStringLiteral("A struct is expected here."), place);
            return value;
        default: return value;
        }
    }

    Value zero(const Type *type)
    {
        const ResolvedType r = resolve(type);
        if (!r.base)
            return Value::integer(0);
        switch (r.base->kind) {
        case TypeKind::Float: return Value::real(0);
        case TypeKind::String:
        case TypeKind::WString: return Value::string({});
        case TypeKind::Special:
            return r.base->special == Special::OleTime ? Value::real(0) : Value::integer(0, true);
        default: {
            const Type *number = numberType(r.base);
            return Value::integer(0, number && number->kind == TypeKind::Int && !number->isSigned);
        }
        }
    }

    // ------------------------------------------------------------ locals

    Slot *findLocal(const QByteArray &name)
    {
        const size_t base = m_frames.back();
        for (size_t k = m_scopes.size(); k-- > base;) {
            const auto found = m_scopes[k].find(name);
            if (found != m_scopes[k].end())
                return &found->second;
        }
        if (base > 0) {
            const auto found = m_scopes[0].find(name);
            if (found != m_scopes[0].end())
                return &found->second;
        }
        return nullptr;
    }

    Found find(const QByteArray &name)
    {
        Found found;
        if ((found.slot = findLocal(name)))
            return found;
        for (size_t k = m_structs.size(); k-- > 0;) {
            const Var &owner = m_vars[size_t(m_structs[k].var)];
            const auto member = owner.members.constFind(name);
            if (member != owner.members.constEnd()) {
                found.var = *member;
                return found;
            }
        }
        const auto constant = p.constants.constFind(name);
        if (constant != p.constants.constEnd()) {
            found.constant = *constant;
            return found;
        }
        static const QHash<QByteArray, qint64> builtins = {
            {"true", 1}, {"false", 0}, {"TRUE", 1}, {"FALSE", 0}, {"NULL", 0}, {"nullptr", 0},
            // colors (SetBackColor etc. are accepted and ignored)
            {"cNone", 0xFFFFFFFF}, {"cBlack", 0x000000}, {"cRed", 0x0000FF}, {"cDkRed", 0x000080}, {"cLtRed", 0x8080FF},
            {"cGreen", 0x00FF00}, {"cDkGreen", 0x008000}, {"cLtGreen", 0x80FF80}, {"cBlue", 0xFF0000}, {"cDkBlue", 0x800000},
            {"cLtBlue", 0xFF8080}, {"cPurple", 0xFF00FF}, {"cDkPurple", 0x800080}, {"cLtPurple", 0xFFE0FF},
            {"cAqua", 0xFFFF00}, {"cDkAqua", 0x808000}, {"cLtAqua", 0xFFFFE0}, {"cYellow", 0x00FFFF}, {"cDkYellow", 0x008080},
            {"cLtYellow", 0x80FFFF}, {"cDkGray", 0x404040}, {"cGray", 0x808080}, {"cSilver", 0xC0C0C0}, {"cLtGray", 0xE0E0E0},
            {"cWhite", 0xFFFFFF},
            // message boxes, FindFirst
            {"idOk", 1}, {"idCancel", 2}, {"idYes", 6}, {"idNo", 7}, {"mbOK", 0}, {"mbYesNo", 4}, {"mbOKCancel", 1},
            {"FINDMETHOD_NORMAL", 0}, {"FINDMETHOD_WILDCARDS", 1}, {"FINDMETHOD_REGEX", 2},
        };
        const auto builtin = builtins.constFind(name);
        if (builtin != builtins.constEnd())
            found.constant = *builtin;
        return found;
    }

    void declareLocals(const Stmt &stmt)
    {
        for (const Declarator &d : stmt.decls) {
            step();
            const ResolvedType r = resolve(stmt.type);
            const Type *base = d.pointers > 0 ? p.pointerType : r.base;
            if (!base || base->kind == TypeKind::Void)
                fail(QStringLiteral("The local variable %1 has no type.").arg(QString::fromUtf8(d.name)), d.place);
            if (base->kind == TypeKind::Struct || base->kind == TypeKind::Union)
                fail(QStringLiteral("Local structs are not supported (%1).").arg(QString::fromUtf8(d.name)), d.place);
            std::vector<const Expr *> dims;
            for (const ExprP &dim : d.dims)
                dims.push_back(dim.get());
            if (d.pointers == 0)
                for (const Expr *dim : r.dims)
                    dims.push_back(dim);
            Slot slot;
            slot.isConst = stmt.isConst;
            if (dims.empty()) {
                slot.type = d.pointers > 0 ? p.pointerType : stmt.type;
                slot.v = d.init ? convert(slot.type, eval(*d.init), d.init->place) : zero(slot.type);
            } else if (dims.size() == 1 && base->isText && !base->isWide) {
                // char s[n]: a string
                slot.type = p.stringType;
                slot.v = Value::string({});
                if (d.init)
                    slot.v = Value::string(toStr(eval(*d.init), d.init->place));
            } else {
                slot.type = base;
                slot.v = localArray(base, dims, 0, d);
                if (!d.initList.empty()) {
                    auto &elements = *slot.v.arr;
                    if (elements.size() < d.initList.size())
                        elements.resize(d.initList.size(), zero(base));
                    for (size_t k = 0; k < d.initList.size(); ++k)
                        elements[k] = convert(base, eval(*d.initList[k]), d.initList[k]->place);
                }
            }
            m_scopes.back()[d.name] = std::move(slot);
        }
    }

    Value localArray(const Type *base, const std::vector<const Expr *> &dims, size_t dim, const Declarator &d)
    {
        qint64 n = 0;
        if (dims[dim])
            n = toInt(eval(*dims[dim]), dims[dim]->place);
        else if (dim == 0)
            n = qint64(d.initList.size());
        if (n < 0 || n > kMaxLocalArray)
            fail(QStringLiteral("The local array %1 has %2 elements (at most %3).").arg(QString::fromUtf8(d.name)).arg(n).arg(kMaxLocalArray), d.place);
        Value array;
        array.k = Value::K::Array;
        array.elemType = base;
        array.arr = std::make_shared<std::vector<Value>>();
        if (dim + 1 < dims.size()) {
            array.arr->reserve(size_t(n));
            for (qint64 k = 0; k < n; ++k)
                array.arr->push_back(localArray(base, dims, dim + 1, d));
        } else {
            array.arr->assign(size_t(n), zero(base));
        }
        return array;
    }

    struct LValue
    {
        Value *v = nullptr;
        const Type *type = nullptr;
        qint64 strIndex = -1;
        bool isConst = false;
    };

    LValue lvalue(const Expr &e)
    {
        if (e.kind == ExprKind::Name) {
            const Found found = find(e.name);
            if (found.slot)
                return {&found.slot->value(), found.slot->valueType(), -1, found.slot->isConst};
            if (found.var >= 0)
                fail(QStringLiteral("%1 is read from the file: changing the file is not supported.").arg(QString::fromUtf8(e.name)), e.place);
            if (found.constant)
                fail(QStringLiteral("%1 is a constant.").arg(QString::fromUtf8(e.name)), e.place);
            fail(QStringLiteral("Unknown name %1.").arg(QString::fromUtf8(e.name)), e.place);
        }
        if (e.kind == ExprKind::Index) {
            LValue base = lvalue(*e.kids[0]);
            const qint64 index = toInt(eval(*e.kids[1]), e.kids[1]->place);
            if (base.v->k == Value::K::Array) {
                if (index < 0 || index >= qint64(base.v->arr->size()))
                    fail(QStringLiteral("Index %1 is outside the array (%2 elements).").arg(index).arg(base.v->arr->size()), e.place);
                if (base.v->arr.use_count() > 1) // copy on write: arrays are values
                    base.v->arr = std::make_shared<std::vector<Value>>(*base.v->arr);
                const Type *elemType = base.v->elemType;
                Value &element = (*base.v->arr)[size_t(index)];
                return {&element, element.k == Value::K::Array ? nullptr : elemType, -1, base.isConst};
            }
            if (base.v->k == Value::K::Str) {
                if (index < 0 || index > kMaxStringBytes)
                    fail(QStringLiteral("Index %1 is outside the string.").arg(index), e.place);
                return {base.v, nullptr, index, base.isConst};
            }
            fail(QStringLiteral("This is not an array."), e.place);
        }
        if (e.kind == ExprKind::Member || e.kind == ExprKind::This)
            fail(QStringLiteral("Template variables are read from the file: changing the file is not supported."), e.place);
        fail(QStringLiteral("This cannot be assigned to."), e.place);
    }

    void store(const LValue &target, Value value, Place place)
    {
        if (target.isConst)
            fail(QStringLiteral("A const variable cannot be changed."), place);
        if (target.strIndex >= 0) {
            const qint64 c = toInt(std::move(value), place);
            QByteArray &s = target.v->s;
            if (target.strIndex >= s.size())
                s.append(QByteArray(target.strIndex - s.size() + 1, '\0'));
            s[target.strIndex] = char(c);
            if (c == 0)
                s.truncate(target.strIndex);
            return;
        }
        if (target.v->k == Value::K::Array && value.k == Value::K::Array) {
            *target.v = std::move(value);
            return;
        }
        if (target.v->k == Value::K::Array) {
            // a string into a local char/uchar array
            const QByteArray s = toStr(std::move(value), place);
            auto &elements = *target.v->arr;
            for (size_t k = 0; k < elements.size(); ++k)
                elements[k] = Value::integer(k < size_t(s.size()) ? static_cast<unsigned char>(s[qsizetype(k)]) : 0);
            return;
        }
        *target.v = target.type ? convert(target.type, std::move(value), place) : loaded(std::move(value));
    }

    // ------------------------------------------------------------ statements

    Flow exec(const Stmt &stmt)
    {
        step();
        if (m_stack.exhausted()) // nested blocks and functions calling functions
            fail(QStringLiteral("The template is nested too deeply."), stmt.place);
        switch (stmt.kind) {
        case StmtKind::Block: {
            m_scopes.emplace_back();
            Flow flow = Flow::Normal;
            for (const StmtP &inner : stmt.stmts) {
                flow = exec(*inner);
                if (flow != Flow::Normal)
                    break;
            }
            m_scopes.pop_back();
            return flow;
        }
        case StmtKind::Expr: eval(*stmt.expr); return Flow::Normal;
        case StmtKind::Decl:
            // `const int X = 5;` is a constant (010), `const char *name;` in a struct a field (C)
            if (stmt.local
                || (stmt.isConst && !stmt.decls.empty()
                    && std::all_of(stmt.decls.begin(), stmt.decls.end(), [](const Declarator &d) { return d.init || !d.initList.empty(); })))
                declareLocals(stmt);
            else
                declareVars(stmt);
            return Flow::Normal;
        case StmtKind::If:
            if (truthy(eval(*stmt.expr), stmt.expr->place))
                return exec(*stmt.body);
            return stmt.elseBody ? exec(*stmt.elseBody) : Flow::Normal;
        case StmtKind::While:
            while (truthy(eval(*stmt.expr), stmt.expr->place)) {
                const Flow flow = exec(*stmt.body);
                if (flow == Flow::Break)
                    break;
                if (flow == Flow::Return)
                    return flow;
            }
            return Flow::Normal;
        case StmtKind::DoWhile:
            do {
                const Flow flow = exec(*stmt.body);
                if (flow == Flow::Break)
                    break;
                if (flow == Flow::Return)
                    return flow;
            } while (truthy(eval(*stmt.expr), stmt.expr->place));
            return Flow::Normal;
        case StmtKind::For: {
            m_scopes.emplace_back();
            Flow result = Flow::Normal;
            if (stmt.init)
                exec(*stmt.init);
            while (!stmt.expr || truthy(eval(*stmt.expr), stmt.expr->place)) {
                const Flow flow = exec(*stmt.body);
                if (flow == Flow::Break)
                    break;
                if (flow == Flow::Return) {
                    result = flow;
                    break;
                }
                if (stmt.step)
                    eval(*stmt.step);
                else
                    step();
            }
            m_scopes.pop_back();
            return result;
        }
        case StmtKind::Switch: return execSwitch(stmt);
        case StmtKind::Break: return Flow::Break;
        case StmtKind::Continue: return Flow::Continue;
        case StmtKind::Return:
            m_return = stmt.expr ? eval(*stmt.expr) : Value();
            return Flow::Return;
        default: return Flow::Normal;
        }
    }

    bool equal(const Value &a, const Value &b, Place place)
    {
        const Value r = binary("==", a, b, place);
        return r.i != 0;
    }

    Flow execSwitch(const Stmt &stmt)
    {
        const Value value = loaded(eval(*stmt.expr));
        if (stmt.body->kind != StmtKind::Block)
            return Flow::Normal;
        const auto &stmts = stmt.body->stmts;
        size_t start = stmts.size();
        size_t fallback = stmts.size();
        for (size_t k = 0; k < stmts.size(); ++k) {
            if (stmts[k]->kind == StmtKind::Case && equal(value, eval(*stmts[k]->expr), stmts[k]->place)) {
                start = k;
                break;
            }
            if (stmts[k]->kind == StmtKind::Default && fallback == stmts.size())
                fallback = k;
        }
        if (start == stmts.size())
            start = fallback;
        m_scopes.emplace_back();
        Flow result = Flow::Normal;
        for (size_t k = start; k < stmts.size(); ++k) {
            const Flow flow = exec(*stmts[k]);
            if (flow == Flow::Break)
                break;
            if (flow != Flow::Normal) {
                result = flow;
                break;
            }
        }
        m_scopes.pop_back();
        return result;
    }

    // ------------------------------------------------------------ expressions

    Value eval(const Expr &e) { return loaded(reference(e)); }

    // Like eval(), but template variables stay references (for members, indexes, startof, ...).
    Value reference(const Expr &e)
    {
        // Deep expression trees recurse here (each level a large frame in MSVC debug builds).
        if (m_stack.exhausted())
            fail(QStringLiteral("The expression is nested too deeply."), e.place);
        switch (e.kind) {
        case ExprKind::Int: return Value::integer(e.i, e.isUnsigned);
        case ExprKind::Float: return Value::real(e.f);
        case ExprKind::String: return Value::string(e.s);
        case ExprKind::Name: {
            const Found found = find(e.name);
            if (found.slot)
                return found.slot->value();
            if (found.var >= 0)
                return Value::ref(found.var);
            if (found.constant)
                return Value::integer(*found.constant);
            fail(QStringLiteral("Unknown name %1.").arg(QString::fromUtf8(e.name)), e.place);
        }
        case ExprKind::This:
            if (m_this.empty())
                fail(QStringLiteral("'this' is only known inside a struct."), e.place);
            return Value::ref(m_this.back());
        case ExprKind::Member: {
            const Value base = reference(*e.kids[0]);
            if (base.k != Value::K::Ref)
                fail(QStringLiteral("Only structs have members (.%1).").arg(QString::fromUtf8(e.name)), e.place);
            int owner = base.var;
            if (m_vars[size_t(owner)].dupArray)
                owner = m_vars[size_t(owner)].elems.back();
            const Var &var = m_vars[size_t(owner)];
            const auto member = var.members.constFind(e.name);
            if (member == var.members.constEnd())
                fail(QStringLiteral("%1 has no member %2.").arg(QString::fromUtf8(var.name), QString::fromUtf8(e.name)), e.place);
            return Value::ref(*member);
        }
        case ExprKind::Index: return index(e);
        default: return evalOther(e);
        }
    }

    Value index(const Expr &e)
    {
        const Value base = reference(*e.kids[0]);
        const qint64 i = toInt(eval(*e.kids[1]), e.kids[1]->place);
        auto outside = [&](qint64 count) {
            fail(QStringLiteral("Index %1 is outside the array (%2 elements).").arg(i).arg(count), e.place);
        };
        switch (base.k) {
        case Value::K::Ref: {
            const Var &var = m_vars[size_t(base.var)];
            if (var.dupArray || var.container) {
                if (i < 0 || i >= qint64(var.elems.size()))
                    outside(qint64(var.elems.size()));
                return Value::ref(var.elems[size_t(i)]);
            }
            if (var.simpleArray) {
                if (i < 0 || i >= var.count)
                    outside(var.count);
                return Value::ref(base.var, i);
            }
            if (var.type && (var.type->kind == TypeKind::String || var.type->kind == TypeKind::WString)) {
                const QByteArray s = load(base.var).s;
                if (i < 0 || i >= s.size())
                    return Value::integer(0);
                return Value::integer(static_cast<signed char>(s[i]));
            }
            if (i == 0)
                return base;
            fail(QStringLiteral("%1 is not an array.").arg(QString::fromUtf8(var.name)), e.place);
        }
        case Value::K::Array:
            if (i < 0 || i >= qint64(base.arr->size()))
                outside(qint64(base.arr->size()));
            return (*base.arr)[size_t(i)];
        case Value::K::Str:
            if (i < 0 || i >= base.s.size())
                return Value::integer(0);
            return Value::integer(static_cast<signed char>(base.s[i]));
        default: fail(QStringLiteral("This is not an array."), e.place);
        }
    }

    Value evalOther(const Expr &e)
    {
        switch (e.kind) {
        case ExprKind::Unary: {
            const QByteArray &op = e.op;
            if (op == "++" || op == "--") {
                const LValue target = lvalue(*e.kids[0]);
                const Value now = binary(op == "++" ? "+" : "-", *target.v, Value::integer(1), e.place);
                store(target, now, e.place);
                return *target.v;
            }
            if (op == "&")
                return reference(*e.kids[0]);
            if (op == "*")
                fail(QStringLiteral("Pointers cannot be followed here."), e.place);
            Value v = eval(*e.kids[0]);
            if (op == "!")
                return Value::integer(!truthy(v, e.place));
            if (v.k == Value::K::Float) {
                if (op == "-")
                    return Value::real(-v.f);
                if (op == "+")
                    return v;
                fail(QStringLiteral("'~' needs an integer."), e.place);
            }
            const qint64 i = toInt(v, e.place);
            if (op == "-")
                return Value::integer(qint64(0 - quint64(i)), v.u);
            if (op == "~")
                return Value::integer(~i, v.u);
            return Value::integer(i, v.u);
        }
        case ExprKind::Postfix: {
            const LValue target = lvalue(*e.kids[0]);
            const Value old = *target.v;
            store(target, binary(e.op == "++" ? "+" : "-", old, Value::integer(1), e.place), e.place);
            return old;
        }
        case ExprKind::Binary: {
            // "a + b + c + ..." is a tree leaning left as deep as the chain is long: walked here
            // without recursion, left to right (a recursion per link ran a Windows debug build
            // out of its 1 MB stack after a few hundred).
            std::vector<const Expr *> chain;
            const Expr *left = &e;
            while (left->kind == ExprKind::Binary && left->kids.size() == 2 && left->kids[0] && left->kids[1]) {
                chain.push_back(left);
                left = left->kids[0].get();
            }
            Value value = eval(*left);
            for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
                Value right = eval(*(*it)->kids[1]);
                value = binary((*it)->op, std::move(value), std::move(right), (*it)->place);
            }
            return value;
        }
        case ExprKind::Logical: {
            const bool left = truthy(eval(*e.kids[0]), e.place);
            if (e.op == "&&")
                return Value::integer(left && truthy(eval(*e.kids[1]), e.place));
            return Value::integer(left || truthy(eval(*e.kids[1]), e.place));
        }
        case ExprKind::Assign: {
            const LValue target = lvalue(*e.kids[0]);
            Value value = e.kids[1]->kind == ExprKind::Name || e.kids[1]->kind == ExprKind::Index ? reference(*e.kids[1]) : eval(*e.kids[1]);
            if (value.k == Value::K::Ref && !(target.v->k == Value::K::Array))
                value = loaded(value);
            if (e.op != "=") {
                const QByteArray op = e.op.left(e.op.size() - 1);
                value = binary(op, target.strIndex >= 0 ? Value::integer(static_cast<signed char>((target.strIndex < target.v->s.size() ? target.v->s.at(target.strIndex) : '\0'))) : *target.v,
                               loaded(value), e.place);
            }
            store(target, std::move(value), e.place);
            return target.strIndex >= 0 ? Value::integer(static_cast<signed char>((target.strIndex < target.v->s.size() ? target.v->s.at(target.strIndex) : '\0'))) : *target.v;
        }
        case ExprKind::Ternary:
            return truthy(eval(*e.kids[0]), e.place) ? reference(*e.kids[1]) : reference(*e.kids[2]);
        case ExprKind::Call: return call(e);
        case ExprKind::Cast: return convert(e.type, eval(*e.kids[0]), e.place);
        case ExprKind::SizeofType: {
            std::optional<qint64> size = staticSize(p, e.type, m_options.pointerSize);
            if (!size)
                fail(QStringLiteral("The size of %1 depends on the file; use sizeof on a variable.").arg(QString::fromUtf8(resolve(e.type).name)), e.place);
            if (!e.kids.empty())
                *size *= toInt(eval(*e.kids[0]), e.place);
            return Value::integer(*size);
        }
        case ExprKind::SizeofExpr: return Value::integer(sizeOf(*e.kids[0]));
        case ExprKind::Comma: {
            Value last;
            for (const ExprP &kid : e.kids)
                last = reference(*kid);
            return last;
        }
        default: fail(QStringLiteral("This expression is not supported."), e.place);
        }
    }

    qint64 varSize(int index) const
    {
        const Var &var = m_vars[size_t(index)];
        for (const StructFrame &frame : m_structs)
            if (frame.var == index && index != 0)
                return std::max(m_pos, frame.maxEnd) - var.start; // still being read
        return var.end - var.start;
    }

    qint64 sizeOf(const Expr &e)
    {
        if (e.kind == ExprKind::Name) {
            if (const Slot *slot = findLocal(e.name)) {
                const Value &v = const_cast<Slot *>(slot)->value();
                if (v.k == Value::K::Str)
                    return v.s.size();
                if (v.k == Value::K::Array) {
                    const std::optional<qint64> one = staticSize(p, v.elemType, m_options.pointerSize);
                    return qint64(v.arr->size()) * one.value_or(1);
                }
                const std::optional<qint64> size = staticSize(p, slot->valueType(), m_options.pointerSize);
                return size.value_or(8);
            }
        }
        const Value v = reference(e);
        if (v.k == Value::K::Ref) {
            if (v.elem >= 0)
                return m_vars[size_t(v.var)].elemSize;
            return varSize(v.var);
        }
        if (v.k == Value::K::Str)
            return v.s.size();
        if (v.k == Value::K::Float)
            return 8;
        return 4;
    }

    Value binary(const QByteArray &op, Value a, Value b, Place place)
    {
        a = loaded(std::move(a));
        b = loaded(std::move(b));
        auto compare = [&](auto x, auto y) -> std::optional<bool> {
            if (op == "==") return x == y;
            if (op == "!=") return x != y;
            if (op == "<") return x < y;
            if (op == ">") return x > y;
            if (op == "<=") return x <= y;
            if (op == ">=") return x >= y;
            return std::nullopt;
        };
        if (a.k == Value::K::Str || b.k == Value::K::Str) {
            const QByteArray x = toStr(a, place);
            const QByteArray y = toStr(b, place);
            if (op == "+") {
                if (qint64(x.size()) + y.size() > kMaxStringBytes)
                    fail(QStringLiteral("The string gets too long."), place);
                return Value::string(x + y);
            }
            if (const std::optional<bool> r = compare(x, y))
                return Value::integer(*r);
            fail(QStringLiteral("'%1' does not work on strings.").arg(QString::fromLatin1(op)), place);
        }
        if (a.k == Value::K::Ref || b.k == Value::K::Ref || a.k == Value::K::Array || b.k == Value::K::Array) {
            // structs compared by identity (rarely useful), nothing else
            if (a.k == Value::K::Ref && b.k == Value::K::Ref && (op == "==" || op == "!="))
                return Value::integer((a.var == b.var) == (op == "=="));
            fail(QStringLiteral("A struct or an array cannot be used in '%1'.").arg(QString::fromLatin1(op)), place);
        }
        if (a.k == Value::K::Void || b.k == Value::K::Void)
            fail(QStringLiteral("This has no value."), place);
        if (a.k == Value::K::Float || b.k == Value::K::Float) {
            const double x = toDouble(a, place);
            const double y = toDouble(b, place);
            if (op == "+") return Value::real(x + y);
            if (op == "-") return Value::real(x - y);
            if (op == "*") return Value::real(x * y);
            if (op == "/") return Value::real(x / y);
            if (const std::optional<bool> r = compare(x, y))
                return Value::integer(*r);
            fail(QStringLiteral("'%1' needs integers.").arg(QString::fromLatin1(op)), place);
        }
        const bool u = a.u || b.u;
        const qint64 x = a.i;
        const qint64 y = b.i;
        const quint64 ux = quint64(x);
        const quint64 uy = quint64(y);
        if (op == "+") return Value::integer(qint64(ux + uy), u);
        if (op == "-") return Value::integer(qint64(ux - uy), u);
        if (op == "*") return Value::integer(qint64(ux * uy), u);
        if (op == "/" || op == "%") {
            if (y == 0)
                fail(QStringLiteral("Division by zero."), place);
            if (u)
                return Value::integer(qint64(op == "/" ? ux / uy : ux % uy), true);
            if (x == std::numeric_limits<qint64>::min() && y == -1)
                return Value::integer(op == "/" ? x : 0);
            return Value::integer(op == "/" ? x / y : x % y);
        }
        if (op == "<<") return Value::integer(y < 0 || y > 63 ? 0 : qint64(ux << y), a.u);
        if (op == ">>") return Value::integer(y < 0 || y > 63 ? 0 : (a.u ? qint64(ux >> y) : x >> y), a.u);
        if (op == "&") return Value::integer(x & y, u);
        if (op == "|") return Value::integer(x | y, u);
        if (op == "^") return Value::integer(x ^ y, u);
        if (u && (x < 0 || y < 0)) {
            if (const std::optional<bool> r = compare(ux, uy))
                return Value::integer(*r);
        }
        if (const std::optional<bool> r = compare(x, y))
            return Value::integer(*r);
        fail(QStringLiteral("Unknown operator '%1'.").arg(QString::fromLatin1(op)), place);
    }

    // ------------------------------------------------------------ attributes

    void applyAttributes(int var, const Attrs &attrs)
    {
        if (attrs.list.empty())
            return;
        const int node = m_vars[size_t(var)].node;
        if (node < 0)
            return;
        for (const Attr *attr : attrs.list) {
            if (!attr->value)
                continue;
            const bool read = attr->name == "read";
            const bool comment = attr->name == "comment";
            const bool name = attr->name == "name";
            if (!read && !comment && !name)
                continue; // format (applied), bgcolor, fgcolor, open, size, optimize, ...: nothing to show
            const QString text = attributeText(var, *attr->value);
            if (read)
                m_nodes[size_t(node)].value = text;
            else if (comment)
                m_nodes[size_t(node)].comment = text;
            else if (!text.isEmpty())
                m_nodes[size_t(node)].name = text;
        }
    }

    // A read/comment/name attribute: a function given the variable, or an expression with `this`.
    QString attributeText(int var, const Expr &value)
    {
        const qint64 savedPos = m_pos;
        ++m_attributeDepth;
        m_this.push_back(var);
        QString result;
        try {
            Value v;
            if (value.kind == ExprKind::Name && p.functions.contains(value.name)) {
                const auto fn = p.functions.value(value.name);
                std::vector<Value> args;
                if (!fn->params.empty())
                    args.push_back(Value::ref(var));
                v = callUser(*fn, args, {}, value.place);
            } else {
                v = eval(value);
            }
            v = loaded(v);
            if (v.k == Value::K::Str)
                result = text(v.s);
            else if (v.k == Value::K::Int)
                result = QString::number(v.i);
            else if (v.k == Value::K::Float)
                result = QString::number(v.f);
        } catch (const RunError &error) {
            result = QStringLiteral("<%1>").arg(error.message);
        }
        m_this.pop_back();
        --m_attributeDepth;
        m_pos = savedPos;
        return shortText(result);
    }

    // ------------------------------------------------------------ functions

    void bindParam(const Param &param, const Value &arg, Value *alias, Place place)
    {
        Slot slot;
        slot.type = param.type;
        if (param.byRef && alias) {
            slot.alias = alias;
            slot.aliasType = param.isArray ? nullptr : param.type;
        } else {
            const ResolvedType r = resolve(param.type);
            const bool keepRef = r.base && (r.base->kind == TypeKind::Struct || r.base->kind == TypeKind::Union);
            if (param.isArray || keepRef)
                slot.v = arg; // arrays and structs: as they are
            else
                slot.v = convert(param.type, arg, place);
        }
        if (!param.name.isEmpty())
            m_scopes.back()[param.name] = std::move(slot);
    }

    Value callUser(const Function &fn, const std::vector<Value> &args, const std::vector<Value *> &aliases, Place place)
    {
        if (args.size() != fn.params.size())
            fail(QStringLiteral("%1 needs %2 arguments, not %3.").arg(QString::fromUtf8(fn.name)).arg(fn.params.size()).arg(args.size()), place);
        if (m_callDepth >= kMaxCallDepth)
            fail(QStringLiteral("Functions call each other more than %1 levels deep.").arg(kMaxCallDepth), place);
        step();
        ++m_callDepth;
        const size_t scopes = m_scopes.size();
        const size_t thisDepth = m_this.size();
        m_scopes.emplace_back();
        m_frames.push_back(m_scopes.size() - 1);
        for (size_t k = 0; k < args.size(); ++k)
            bindParam(fn.params[k], args[k], k < aliases.size() ? aliases[k] : nullptr, place);
        m_return = Value();
        Flow flow = Flow::Normal;
        try {
            flow = exec(*fn.body);
        } catch (...) {
            m_frames.pop_back();
            while (m_scopes.size() > scopes) // blocks left by the error
                m_scopes.pop_back();
            m_this.resize(thisDepth);
            --m_callDepth;
            throw;
        }
        m_frames.pop_back();
        m_scopes.pop_back();
        --m_callDepth;
        Value result = flow == Flow::Return ? m_return : Value();
        const ResolvedType r = resolve(fn.returns);
        if (r.base && r.base->kind != TypeKind::Void && result.k != Value::K::Void)
            return convert(fn.returns, std::move(result), place);
        return result;
    }

    Value call(const Expr &e)
    {
        if (const auto fn = p.functions.value(e.name)) {
            std::vector<Value> args;
            std::vector<Value *> aliases;
            for (size_t k = 0; k < e.kids.size(); ++k) {
                const Expr &arg = *e.kids[k];
                const bool byRef = k < fn->params.size() && fn->params[k].byRef;
                Value *alias = nullptr;
                if (byRef && (arg.kind == ExprKind::Name || arg.kind == ExprKind::Index)) {
                    if (arg.kind == ExprKind::Name && !findLocal(arg.name)) {
                        // a template variable: passed as a reference anyway
                    } else {
                        const LValue target = lvalue(arg);
                        if (target.strIndex < 0)
                            alias = target.v;
                    }
                }
                args.push_back(reference(arg));
                aliases.push_back(alias);
            }
            return callUser(*fn, args, aliases, e.place);
        }
        return builtin(e);
    }

    // Printf-style formatting.
    QByteArray format(const std::vector<const Expr *> &args, size_t first, Place place)
    {
        if (first >= args.size())
            fail(QStringLiteral("The format string is missing."), place);
        const QByteArray fmt = toStr(eval(*args[first]), place);
        size_t next = first + 1;
        auto nextArg = [&]() -> Value {
            if (next >= args.size())
                fail(QStringLiteral("The format string needs more arguments."), place);
            return eval(*args[next++]);
        };
        QByteArray out;
        for (qsizetype k = 0; k < fmt.size(); ++k) {
            const char c = fmt[k];
            if (c != '%') {
                out += c;
                continue;
            }
            if (k + 1 < fmt.size() && fmt[k + 1] == '%') {
                out += '%';
                ++k;
                continue;
            }
            QByteArray spec = "%";
            ++k;
            while (k < fmt.size() && QByteArrayView("-+ #0").contains(fmt[k]))
                spec += fmt[k++];
            while (k < fmt.size() && (std::isdigit(static_cast<unsigned char>(fmt[k])) || fmt[k] == '*')) {
                if (fmt[k] == '*')
                    spec += QByteArray::number(toInt(nextArg(), place));
                else
                    spec += fmt[k];
                ++k;
            }
            if (k < fmt.size() && fmt[k] == '.') {
                spec += fmt[k++];
                while (k < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[k])))
                    spec += fmt[k++];
            }
            while (k < fmt.size() && QByteArrayView("hlLqjzt").contains(fmt[k]))
                ++k;
            if (k + 2 < fmt.size() && fmt.mid(k, 3) == "I64")
                k += 3;
            if (k >= fmt.size())
                break;
            const char conv = fmt[k];
            char buffer[512];
            switch (conv) {
            case 'd':
            case 'i': {
                spec += "lld";
                std::snprintf(buffer, sizeof buffer, spec.constData(), static_cast<long long>(toInt(nextArg(), place)));
                out += buffer;
                break;
            }
            case 'u':
            case 'x':
            case 'X':
            case 'o': {
                spec += "ll";
                spec += conv;
                const Value v = nextArg();
                std::snprintf(buffer, sizeof buffer, spec.constData(), static_cast<unsigned long long>(toInt(v, place)));
                out += buffer;
                break;
            }
            case 'b': {
                const quint64 v = quint64(toInt(nextArg(), place));
                out += QByteArray::number(v, 2);
                break;
            }
            case 'c': {
                spec += 'c';
                std::snprintf(buffer, sizeof buffer, spec.constData(), int(toInt(nextArg(), place)));
                out += buffer;
                break;
            }
            case 's': {
                const QByteArray s = toStr(nextArg(), place);
                spec += 's';
                const qsizetype need = s.size() + 512;
                QByteArray big(need, '\0');
                const int n = std::snprintf(big.data(), size_t(need), spec.constData(), s.constData());
                out += big.left(std::max(0, std::min<int>(n, int(need) - 1)));
                break;
            }
            case 'f':
            case 'F':
            case 'e':
            case 'E':
            case 'g':
            case 'G':
            case 'a':
            case 'A': {
                spec += conv;
                std::snprintf(buffer, sizeof buffer, spec.constData(), toDouble(nextArg(), place));
                out += buffer;
                break;
            }
            default: out += spec + conv; break;
            }
        }
        return out;
    }

    void print(const QByteArray &text)
    {
        m_outputBuffer += text;
        if (m_outputBuffer.size() > 1024 * 1024)
            m_outputBuffer = m_outputBuffer.right(1024 * 1024);
    }

    void flushOutput()
    {
        if (m_outputBuffer.isEmpty())
            return;
        QString all = text(m_outputBuffer);
        if (all.endsWith(QLatin1Char('\n')))
            all.chop(1);
        m_output += all.split(QLatin1Char('\n'));
        m_outputBuffer.clear();
        if (m_output.size() > 10000)
            m_output = m_output.mid(m_output.size() - 10000);
    }

    qint64 findFirst(const QByteArray &needle, bool matchCase, qint64 from, qint64 to, Place place)
    {
        if (needle.isEmpty())
            return -1;
        m_find = needle;
        m_findCase = matchCase;
        m_findEnd = to;
        const QByteArray lowerNeedle = needle.toLower();
        const qint64 chunk = 1 << 20;
        for (qint64 pos = std::max<qint64>(0, from); pos < to; pos += chunk - needle.size() + 1) {
            step();
            if (m_cancelled)
                throw CancelRun{};
            const QByteArray data = m_read(pos, std::min(chunk, to - pos));
            const qsizetype found = matchCase ? data.indexOf(needle) : data.toLower().indexOf(lowerNeedle);
            if (found >= 0) {
                m_findLast = pos + found;
                return m_findLast;
            }
            if (data.size() < needle.size() || pos + data.size() >= to)
                break;
        }
        Q_UNUSED(place);
        m_findLast = -1;
        return -1;
    }

    QByteArray readString(qint64 pos, qint64 maxLen, int unit, Place place)
    {
        if (pos < 0 || pos >= m_size)
            fail(QStringLiteral("ReadString at %1 is outside the file.").arg(pos), place);
        qint64 end = terminator(pos, unit, place);
        if (maxLen >= 0)
            end = std::min(end, pos + maxLen * unit);
        QByteArray raw = bytes(pos, end - pos);
        if (unit == 2) {
            if (raw.endsWith(QByteArray(2, '\0')))
                raw.chop(2);
            return utf16ToBytes(raw, m_big);
        }
        if (raw.endsWith('\0'))
            raw.chop(1);
        return raw;
    }

    Value builtin(const Expr &e)
    {
        const QByteArray &name = e.name;
        const Place place = e.place;
        std::vector<const Expr *> a;
        for (const ExprP &kid : e.kids)
            a.push_back(kid.get());
        auto need = [&](size_t min, size_t max) {
            if (a.size() < min || a.size() > max)
                fail(QStringLiteral("%1 needs %2 arguments.").arg(QString::fromUtf8(name)).arg(min == max ? QString::number(min) : QStringLiteral("%1 to %2").arg(min).arg(max)), place);
        };
        auto intArg = [&](size_t n) { return toInt(eval(*a[n]), a[n]->place); };
        auto strArg = [&](size_t n) { return toStr(eval(*a[n]), a[n]->place); };
        auto dblArg = [&](size_t n) { return toDouble(eval(*a[n]), a[n]->place); };
        auto posArg = [&](size_t n) { return a.size() > n ? intArg(n) : m_pos; };

        // Reading numbers at a position (default: the current one).
        struct ReadFn
        {
            int size;
            bool isSigned;
            int kind; // 0 int, 1 float, 2 half
        };
        static const QHash<QByteArray, ReadFn> readers = {
            {"ReadByte", {1, true, 0}},    {"ReadChar", {1, true, 0}},     {"ReadUByte", {1, false, 0}},
            {"ReadUChar", {1, false, 0}},  {"ReadShort", {2, true, 0}},    {"ReadUShort", {2, false, 0}},
            {"ReadInt", {4, true, 0}},     {"ReadUInt", {4, false, 0}},    {"ReadLong", {4, true, 0}},
            {"ReadULong", {4, false, 0}},  {"ReadInt64", {8, true, 0}},    {"ReadUInt64", {8, false, 0}},
            {"ReadQuad", {8, true, 0}},    {"ReadUQuad", {8, false, 0}},   {"ReadFloat", {4, true, 1}},
            {"ReadDouble", {8, true, 1}},  {"ReadHFloat", {2, true, 2}},   {"ReadWChar", {2, false, 0}},
        };
        if (const auto reader = readers.constFind(name); reader != readers.constEnd()) {
            need(0, 1);
            const qint64 pos = posArg(0);
            if (pos < 0 || pos + reader->size > m_size)
                fail(QStringLiteral("%1(%2) reads past the end of the file (%3 bytes).").arg(QString::fromUtf8(name)).arg(pos).arg(m_size), place);
            const quint64 raw = unsignedAt(pos, reader->size, m_big);
            if (reader->kind == 1) {
                if (reader->size == 4) {
                    float f;
                    const quint32 bits = quint32(raw);
                    std::memcpy(&f, &bits, 4);
                    return Value::real(f);
                }
                double d;
                std::memcpy(&d, &raw, 8);
                return Value::real(d);
            }
            if (reader->kind == 2)
                return Value::real(halfToDouble(quint16(raw)));
            if (reader->isSigned && reader->size < 8) {
                const int shift = 64 - 8 * reader->size;
                return Value::integer(qint64(raw << shift) >> shift);
            }
            return Value::integer(qint64(raw), !reader->isSigned);
        }

        if (name == "FTell") return Value::integer(m_pos);
        if (name == "FileSize") return Value::integer(m_size);
        if (name == "FEof") return Value::integer(m_pos >= m_size);
        if (name == "FSeek" || name == "FSkip") {
            need(1, 1);
            const qint64 target = name == "FSeek" ? intArg(0) : m_pos + intArg(0);
            if (target < 0 || target > m_size)
                return Value::integer(-1);
            m_pos = target;
            m_structs.back().unitStart = -1;
            return Value::integer(0);
        }
        if (name == "GetFileName" || name == "GetFileNameW") return Value::string(m_options.fileName.toUtf8());
        if (name == "LittleEndian") { m_big = false; return {}; }
        if (name == "BigEndian") { m_big = true; return {}; }
        if (name == "IsBigEndian") return Value::integer(m_big);
        if (name == "IsLittleEndian") return Value::integer(!m_big);
        if (name == "BitfieldLeftToRight") { m_bitOrder = 1; return {}; }
        if (name == "BitfieldRightToLeft") { m_bitOrder = -1; return {}; }
        if (name == "BitfieldEnablePadding" || name == "BitfieldDisablePadding") return {};
        if (name == "DisplayFormatHex") { m_defaultFormat = 16; return {}; }
        if (name == "DisplayFormatDecimal") { m_defaultFormat = 0; return {}; }
        if (name == "DisplayFormatOctal") { m_defaultFormat = 8; return {}; }
        if (name == "DisplayFormatBinary") { m_defaultFormat = 2; return {}; }
        static const QSet<QByteArray> ignored = {"SetBackColor", "SetForeColor", "SetColor", "RequiresVersion", "RequiresFile",
                                                 "OutputPaneClear", "ClearOutputPane", "StatusMessage", "Sleep",
                                                 "SetCursorPos", "SetSelection", "AddBookmark", "RemoveBookmark",
                                                 "DisasmSetMode", "SetEvalResult"};
        if (ignored.contains(name)) {
            for (const Expr *arg : a) // still evaluated: errors in them show
                eval(*arg);
            return Value::integer(0);
        }
        if (name == "Printf") { print(format(a, 0, place)); return Value::integer(0); }
        if (name == "Warning") { print("Warning: " + format(a, 0, place) + '\n'); return Value::integer(0); }
        if (name == "MessageBox") {
            need(3, 64);
            print(strArg(1) + ": " + format(a, 2, place) + '\n');
            return Value::integer(1);
        }
        if (name == "Exit" || name == "Terminate") throw ExitRun{};
        if (name == "Assert") {
            need(1, 2);
            if (!truthy(eval(*a[0]), place))
                fail(a.size() > 1 ? QString::fromUtf8(strArg(1)) : QStringLiteral("Assert failed."), place);
            return {};
        }
        if (name == "Str") return Value::string(format(a, 0, place));
        if (name == "SPrintf") {
            need(2, 64);
            const QByteArray s = format(a, 1, place);
            store(lvalue(*a[0]), Value::string(s), place);
            return Value::string(s);
        }
        if (name == "Strlen") { need(1, 1); return Value::integer(strArg(0).size()); }
        if (name == "Strcmp" || name == "Stricmp") {
            need(2, 2);
            QByteArray x = strArg(0);
            QByteArray y = strArg(1);
            if (name == "Stricmp") { x = x.toLower(); y = y.toLower(); }
            return Value::integer(x < y ? -1 : x > y ? 1 : 0);
        }
        if (name == "Strncmp" || name == "Strnicmp") {
            need(3, 3);
            const qint64 n = intArg(2);
            QByteArray x = strArg(0).left(n);
            QByteArray y = strArg(1).left(n);
            if (name == "Strnicmp") { x = x.toLower(); y = y.toLower(); }
            return Value::integer(x < y ? -1 : x > y ? 1 : 0);
        }
        if (name == "Strstr") { need(2, 2); return Value::integer(strArg(0).indexOf(strArg(1))); }
        if (name == "Strchr") { need(2, 2); return Value::integer(strArg(0).indexOf(char(intArg(1)))); }
        if (name == "SubStr") {
            need(2, 3);
            const QByteArray s = strArg(0);
            const qint64 start = intArg(1);
            const qint64 count = a.size() > 2 ? intArg(2) : -1;
            if (start < 0 || start > s.size())
                return Value::string({});
            return Value::string(count < 0 ? s.mid(start) : s.mid(start, count));
        }
        if (name == "Strcpy" || name == "Strcat" || name == "Strncpy") {
            need(2, 3);
            const LValue target = lvalue(*a[0]);
            QByteArray s = strArg(1);
            if (name == "Strncpy") s = s.left(intArg(2));
            if (name == "Strcat") s = toStr(*target.v, place) + s;
            store(target, Value::string(s), place);
            return {};
        }
        if (name == "StrDel") {
            need(3, 3);
            const LValue target = lvalue(*a[0]);
            QByteArray s = toStr(*target.v, place);
            s.remove(intArg(1), intArg(2));
            store(target, Value::string(s), place);
            return {};
        }
        if (name == "ToUpper" || name == "ToLower") {
            need(1, 1);
            const qint64 c = intArg(0);
            if (name == "ToUpper" && c >= 'a' && c <= 'z') return Value::integer(c - 32);
            if (name == "ToLower" && c >= 'A' && c <= 'Z') return Value::integer(c + 32);
            return Value::integer(c);
        }
        if (name == "Atoi") { need(1, 1); return Value::integer(strArg(0).trimmed().toLongLong()); }
        if (name == "Atof") { need(1, 1); return Value::real(strArg(0).trimmed().toDouble()); }
        if (name == "BinaryStrToInt") {
            need(1, 1);
            bool ok = false;
            return Value::integer(strArg(0).trimmed().toLongLong(&ok, 2));
        }
        if (name == "IntToBinaryStr") { need(1, 3); return Value::string(QByteArray::number(quint64(intArg(0)), 2)); }
        if (name == "WStringToString" || name == "StringToWString") { need(1, 2); return Value::string(strArg(0)); }
        if (name == "EnumToString") {
            need(1, 1);
            const Value v = reference(*a[0]);
            const Type *type = v.k == Value::K::Ref ? m_vars[size_t(v.var)].type : nullptr;
            if (!type && a[0]->kind == ExprKind::Name)
                if (const Slot *slot = findLocal(a[0]->name))
                    type = resolve(slot->type).base;
            const qint64 value = toInt(v, place);
            if (type && type->kind == TypeKind::Enum)
                for (const auto &[n, i] : type->enumerators)
                    if (i == value)
                        return Value::string(n);
            return Value::string({});
        }
        if (name == "Abs") {
            need(1, 1);
            const Value v = eval(*a[0]);
            if (v.k == Value::K::Float) return Value::real(std::fabs(v.f));
            const qint64 i = toInt(v, place);
            return Value::integer(i < 0 ? -i : i);
        }
        if (name == "Min" || name == "Max") {
            need(2, 2);
            const Value x = eval(*a[0]);
            const Value y = eval(*a[1]);
            const bool less = binary("<", x, y, place).i != 0;
            return (name == "Min") == less ? x : y;
        }
        if (name == "Ceil") { need(1, 1); return Value::real(std::ceil(dblArg(0))); }
        if (name == "Floor") { need(1, 1); return Value::real(std::floor(dblArg(0))); }
        if (name == "Sqrt") { need(1, 1); return Value::real(std::sqrt(dblArg(0))); }
        if (name == "Pow") { need(2, 2); return Value::real(std::pow(dblArg(0), dblArg(1))); }
        if (name == "Exp") { need(1, 1); return Value::real(std::exp(dblArg(0))); }
        if (name == "Log") { need(1, 1); return Value::real(std::log(dblArg(0))); }
        if (name == "startof") {
            need(1, 1);
            const Value v = reference(*a[0]);
            if (v.k != Value::K::Ref)
                fail(QStringLiteral("startof needs a template variable."), place);
            const Var &var = m_vars[size_t(v.var)];
            return Value::integer(v.elem >= 0 ? var.start + v.elem * var.elemSize : var.start);
        }
        if (name == "exists") {
            need(1, 1);
            try {
                reference(*a[0]);
                return Value::integer(1);
            } catch (const RunError &) {
                return Value::integer(0);
            }
        }
        if (name == "function_exists") {
            need(1, 1);
            return Value::integer(a[0]->kind == ExprKind::Name && p.functions.contains(a[0]->name));
        }
        if (name == "parentof") {
            need(1, 1);
            const Value v = reference(*a[0]);
            if (v.k != Value::K::Ref || m_vars[size_t(v.var)].parent <= 0)
                fail(QStringLiteral("parentof needs a variable inside a struct."), place);
            return Value::ref(m_vars[size_t(v.var)].parent);
        }
        if (name == "ReadString" || name == "ReadWString" || name == "ReadLine") {
            need(0, 2);
            const qint64 pos = posArg(0);
            const qint64 maxLen = a.size() > 1 ? intArg(1) : -1;
            if (name == "ReadLine") {
                const QByteArray line = readString(pos, maxLen, 1, place);
                const qsizetype nl = line.indexOf('\n');
                return Value::string(nl >= 0 ? line.left(nl + 1) : line);
            }
            return Value::string(readString(pos, maxLen, name == "ReadWString" ? 2 : 1, place));
        }
        if (name == "ReadBytes") {
            need(3, 3);
            const LValue target = lvalue(*a[0]);
            const qint64 pos = intArg(1);
            const qint64 n = intArg(2);
            if (pos < 0 || n < 0 || pos + n > m_size)
                fail(QStringLiteral("ReadBytes(%1, %2) reads past the end of the file.").arg(pos).arg(n), place);
            if (n > kMaxLocalArray)
                fail(QStringLiteral("ReadBytes reads at most %1 bytes.").arg(kMaxLocalArray), place);
            const QByteArray data = bytes(pos, n);
            if (target.v->k == Value::K::Array) {
                auto &elements = *target.v->arr;
                if (elements.size() < size_t(n))
                    elements.resize(size_t(n), Value::integer(0));
                for (qint64 k = 0; k < n; ++k)
                    elements[size_t(k)] = convert(target.v->elemType, Value::integer(static_cast<unsigned char>(data[k])), place);
            } else {
                store(target, Value::string(data), place);
            }
            return {};
        }
        if (name == "FindFirst") {
            need(1, 9);
            const Value data = eval(*a[0]);
            if (data.k != Value::K::Str)
                fail(QStringLiteral("FindFirst searches for text only here."), place);
            const bool matchCase = a.size() > 1 ? intArg(1) != 0 : true;
            const qint64 start = a.size() > 6 ? intArg(6) : 0;
            const qint64 size = a.size() > 7 ? intArg(7) : 0;
            const qint64 end = size > 0 ? std::min(m_size, start + size) : m_size;
            return Value::integer(findFirst(data.s, matchCase, start, end, place));
        }
        if (name == "FindNext") {
            if (m_findLast < 0)
                return Value::integer(-1);
            return Value::integer(findFirst(m_find, m_findCase, m_findLast + 1, m_findEnd, place));
        }
        if (name == "DosDateToString" || name == "DosTimeToString" || name == "FileTimeToString" || name == "OleTimeToString"
            || name == "TimeTToString" || name == "Time64TToString") {
            need(1, 2);
            const Special special = name == "DosDateToString" ? Special::DosDate
                : name == "DosTimeToString"                   ? Special::DosTime
                : name == "FileTimeToString"                  ? Special::FileTime
                : name == "OleTimeToString"                   ? Special::OleTime
                                                              : Special::TimeT;
            return Value::string(dateText(special, eval(*a[0])).toUtf8());
        }

        static const QSet<QByteArray> changing = {
            "WriteByte", "WriteUByte", "WriteShort", "WriteUShort", "WriteInt", "WriteUInt", "WriteInt64", "WriteUInt64",
            "WriteQuad", "WriteUQuad", "WriteFloat", "WriteDouble", "WriteHFloat", "WriteString", "WriteWString", "WriteBytes",
            "InsertBytes", "DeleteBytes", "OverwriteBytes", "FileNew", "FileOpen", "FileSave", "FileSaveRange", "FileClose",
            "FileSelect", "FileExists", "FileDelete", "FileCopy", "FileMove", "FPrintf", "Exec", "RunTemplate", "RunScript",
            "SetClipboardString", "MakeDir", "ExportFile", "ImportFile", "InputString", "InputNumber", "InputOpenFileName",
            "InputSaveFileName", "InputDirectory", "InputRadioButtonBox", "InputWString", "InputFloat"};
        if (changing.contains(name) || name.startsWith("Write") || name.startsWith("Insert"))
            fail(QStringLiteral("%1 would change files, ask for input or run programs; templates here only read.").arg(QString::fromUtf8(name)), place);
        fail(QStringLiteral("Unknown function %1.").arg(QString::fromUtf8(name)), place);
    }

    struct CacheEntry
    {
        qint64 index;
        QByteArray data;
        quint64 used;
    };

    const Program &p;
    qint64 m_size;
    const BinaryTemplate::Reader &m_read;
    const std::atomic_bool &m_cancelled;
    TemplateRunOptions m_options;

    qint64 m_pos = 0;
    bool m_big = false;
    int m_bitOrder = 0; // 0: by the byte order, 1: left to right, -1: right to left
    int m_defaultFormat = 0;
    qint64 m_steps = 0;
    int m_callDepth = 0;
    int m_attributeDepth = 0;
    StackBudget m_stack; // from where the run started

    std::vector<Var> m_vars;
    std::vector<TemplateNode> m_nodes;
    std::vector<StructFrame> m_structs;
    std::deque<Scope> m_scopes;
    std::vector<size_t> m_frames;
    std::vector<int> m_this;
    Value m_return;

    std::vector<CacheEntry> m_cache;
    quint64 m_cacheClock = 0;

    QByteArray m_outputBuffer;
    QStringList m_output;

    QByteArray m_find;
    bool m_findCase = true;
    qint64 m_findLast = -1;
    qint64 m_findEnd = 0;
};

} // namespace

TemplateResult execute(const Program &program, qint64 size, const BinaryTemplate::Reader &read, const std::atomic_bool &cancelled,
                       const TemplateRunOptions &options)
{
    Interpreter interpreter(program, size, read, cancelled, options);
    return interpreter.run();
}

} // namespace wplus::bt
