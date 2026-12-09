#include "editor/KeySort.h"
#include "editor/StructureChildren.h"

#include <QCoreApplication>

#include <algorithm>
#include <numeric>
#include <vector>

namespace wplus::KeySort {

namespace {

class Text
{
    Q_DECLARE_TR_FUNCTIONS(wplus::KeySort)
};

using Kind = StructureNode::Kind;

constexpr int kMaxDepth = 2000; // deeper documents are not sorted (the walk is recursive)

struct Span
{
    qint64 start = 0;
    qint64 end = 0;
};

class Sorter
{
public:
    Sorter(const StructureTree &tree, QByteArrayView text, const QString &formatId, qint64 from, qint64 to, Order order,
           const std::function<QString(QByteArrayView)> &decode)
        : m_nodes(tree.nodes)
        , m_text(text)
        , m_children(tree.nodes)
        , m_from(from)
        , m_to(to)
        , m_order(order)
        , m_decode(decode)
        , m_json(formatId == QLatin1String("json"))
        , m_ini(formatId == QLatin1String("ini"))
    {
    }

    bool run(QByteArray &out)
    {
        out.reserve(m_text.size());
        return render(-1, 0, m_text.size(), out, 0) && out.size() == m_text.size();
    }
    int moved() const { return m_moved; }

private:
    qint64 lineStart(qint64 p) const
    {
        while (p > 0 && m_text[p - 1] != '\n')
            --p;
        return p;
    }

    bool blank(char c) const { return c == ' ' || c == '\t'; }

    bool isComment(qint64 p) const
    {
        if (m_json)
            return p + 1 < m_text.size() && m_text[p] == '/' && m_text[p + 1] == '/';
        return m_text[p] == '#' || (m_ini && m_text[p] == ';');
    }

    // An entry: from its key (with the quote) or a comment line directly above it, to its
    // value's end; in YAML and INI up to the end of the line (a comment after the value).
    Span entrySpan(int index, qint64 bound) const
    {
        const StructureNode &s = m_nodes[size_t(index)];
        qint64 start = s.start;
        qint64 end = std::min<qint64>(s.end, m_text.size());
        if (s.nameStart >= 0 && s.nameStart < start) { // JSON, INI: the key comes before the node
            start = s.nameStart;
            if (start > 0 && (m_text[start - 1] == '"' || m_text[start - 1] == '\''))
                --start;
        }
        if (!m_json) {
            while (end > start && (m_text[end - 1] == '\n' || m_text[end - 1] == '\r'))
                --end;
            qint64 q = end;
            while (q < m_text.size() && blank(m_text[q]))
                ++q;
            if (q >= m_text.size() || m_text[q] == '\n' || m_text[q] == '\r' || isComment(q)) {
                while (q < m_text.size() && m_text[q] != '\n' && m_text[q] != '\r')
                    ++q;
                end = q;
            }
        }
        // Comment lines directly above (only for an entry that starts its line).
        qint64 p = lineStart(start);
        if (std::all_of(m_text.begin() + p, m_text.begin() + start, [this](char c) { return blank(c); })) {
            while (p > 0) {
                const qint64 previous = lineStart(p - 1);
                qint64 first = previous;
                while (first < p - 1 && blank(m_text[first]))
                    ++first;
                if (previous < bound || first >= p - 1 || !isComment(first))
                    break;
                start = first;
                p = previous;
            }
        }
        return {start, std::max(start, end)};
    }

    // Can this entry change places? Keys of objects, mappings and sections; not sections
    // themselves, not array items.
    bool movable(int index, int parent) const
    {
        const StructureNode &s = m_nodes[size_t(index)];
        if (s.nameStart < 0 || s.kind == Kind::Section)
            return false;
        if (parent < 0)
            return m_ini; // keys before the first section
        const Kind kind = m_nodes[size_t(parent)].kind;
        return kind == Kind::Object || kind == Kind::Section;
    }

    QString keyOf(int index) const
    {
        const StructureNode &s = m_nodes[size_t(index)];
        const QByteArrayView raw = m_text.mid(s.nameStart, s.nameLength);
        return m_decode ? m_decode(raw) : QString::fromUtf8(raw);
    }

    // Writes [from, to) of the text with the entries of `node` and of everything below sorted.
    bool render(int node, qint64 from, qint64 to, QByteArray &out, int depth)
    {
        if (depth > kMaxDepth)
            return false;
        const int count = m_children.count(node);
        if (count == 0) {
            out.append(m_text.mid(from, to - from));
            return true;
        }
        const int *children = m_children.begin(node);
        std::vector<Span> spans(static_cast<size_t>(count));
        std::vector<int> moving; // positions of the entries that are sorted
        // A mapping in a YAML list starts at its first key: children may start where it starts.
        qint64 bound = node >= 0 ? m_nodes[size_t(node)].start : 0;
        for (int i = 0; i < count; ++i) {
            const int child = children[i];
            const StructureNode &s = m_nodes[size_t(child)];
            const bool entry = movable(child, node);
            Span span = entry ? entrySpan(child, bound) : Span{s.start, std::min<qint64>(s.end, m_text.size())};
            if (span.start < bound || span.start < from || span.end > to)
                return false; // overlapping or outside its parent: never guess
            spans[size_t(i)] = span;
            if (entry && span.start >= m_from && span.end <= m_to)
                moving.push_back(i);
            bound = span.end;
        }
        // The sorted entries take the places of the moving ones; the others stay.
        std::vector<int> target(static_cast<size_t>(count));
        std::iota(target.begin(), target.end(), 0);
        if (moving.size() > 1) {
            std::vector<QString> keys(static_cast<size_t>(count));
            for (const int i : moving)
                keys[size_t(i)] = keyOf(children[i]);
            std::vector<int> sorted = moving;
            std::stable_sort(sorted.begin(), sorted.end(), [&](int a, int b) {
                const int c = naturalCompare(keys[size_t(a)], keys[size_t(b)]);
                return m_order == Order::Ascending ? c < 0 : c > 0;
            });
            for (size_t k = 0; k < moving.size(); ++k) {
                target[size_t(moving[k])] = sorted[k];
                if (sorted[k] != moving[k])
                    ++m_moved;
            }
        }
        qint64 position = from;
        for (int i = 0; i < count; ++i) {
            const Span &place = spans[size_t(i)];
            const int who = target[size_t(i)];
            out.append(m_text.mid(position, place.start - position));
            if (!render(children[who], spans[size_t(who)].start, spans[size_t(who)].end, out, depth + 1))
                return false;
            position = place.end;
        }
        out.append(m_text.mid(position, to - position));
        return true;
    }

    const std::vector<StructureNode> &m_nodes;
    QByteArrayView m_text;
    StructureChildren m_children;
    qint64 m_from;
    qint64 m_to;
    Order m_order;
    const std::function<QString(QByteArrayView)> &m_decode;
    bool m_json;
    bool m_ini;
    int m_moved = 0;
};

// The value of a run of digits at `i` (leading zeros skipped), and where it ends.
QStringView digitsAt(QStringView text, qsizetype &i)
{
    const qsizetype start = i;
    while (i < text.size() && text[i].isDigit())
        ++i;
    QStringView run = text.mid(start, i - start);
    while (run.size() > 1 && run.front() == u'0')
        run = run.mid(1);
    return run;
}

} // namespace

bool supports(const QString &formatId)
{
    return formatId == QLatin1String("json") || formatId == QLatin1String("yaml") || formatId == QLatin1String("ini");
}

int naturalCompare(QStringView a, QStringView b)
{
    qsizetype i = 0;
    qsizetype j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i].isDigit() && b[j].isDigit()) {
            const QStringView x = digitsAt(a, i);
            const QStringView y = digitsAt(b, j);
            if (x.size() != y.size())
                return x.size() < y.size() ? -1 : 1;
            if (const int c = x.compare(y); c != 0)
                return c < 0 ? -1 : 1;
            continue;
        }
        const QChar x = a[i].toCaseFolded();
        const QChar y = b[j].toCaseFolded();
        if (x != y)
            return x < y ? -1 : 1;
        ++i;
        ++j;
    }
    if (i < a.size() || j < b.size())
        return i < a.size() ? 1 : -1;
    const int c = a.compare(b); // only case (or leading zeros) differs
    return c < 0 ? -1 : c > 0 ? 1 : 0;
}

Result sort(const StructureTree &tree, QByteArrayView text, const QString &formatId, qint64 from, qint64 to, Order order,
            const std::function<QString(QByteArrayView)> &decode)
{
    Result result;
    if (!supports(formatId)) {
        result.error = Text::tr("Keys can be sorted in JSON, YAML and INI files.");
        return result;
    }
    // Comments in JSON are reported as errors, but they do not hinder sorting (JSONC files).
    const auto isComment = [&](const SyntaxError &e) {
        const QByteArrayView at = text.mid(std::min<qint64>(e.offset, text.size()), 2);
        return at == "//" || at == "/*";
    };
    if (std::any_of(tree.errors.begin(), tree.errors.end(),
                    [&](const SyntaxError &e) { return e.severity == SyntaxError::Severity::Error && !isComment(e); })) {
        result.error = Text::tr("The text has syntax errors; correct them first (View > Syntax Errors lists them).");
        return result;
    }
    Sorter sorter(tree, text, formatId, from, to, order, decode);
    if (!sorter.run(result.text)) {
        result.text.clear();
        result.error = Text::tr("The structure of the text could not be sorted safely.");
        return result;
    }
    result.ok = true;
    result.moved = sorter.moved();
    return result;
}

} // namespace wplus::KeySort
