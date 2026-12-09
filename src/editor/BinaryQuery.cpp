#include "BinaryQuery.h"

#include <QRegularExpression>

namespace wplus::BinaryQuery {

namespace {

using ValuePath::Literal;

enum Attribute : int { None = 0, Offset, Size, End, Type };

struct Ref
{
    int index = -1; // -1: the virtual root above the top parts
    int attribute = None;
};

// The name without a trailing "[n]" (parts declared again in a template, repeated sections).
QStringView baseName(const QString &name)
{
    if (name.endsWith(QLatin1Char(']'))) {
        const qsizetype open = name.lastIndexOf(QLatin1Char('['));
        if (open > 0)
            return QStringView(name).left(open);
    }
    return QStringView(name);
}

class Model
{
public:
    using Node = Ref;
    using Name = QString;
    static constexpr bool kOrdered = true;

    explicit Model(const BinaryStructure &structure)
        : m_regions(structure.regions)
    {
        // Children of each part in order (parents come before their children).
        const size_t n = m_regions.size();
        m_first.assign(n + 2, 0);
        for (const BinaryRegion &region : m_regions)
            ++m_first[size_t(region.parent + 1) + 1];
        for (size_t k = 1; k < m_first.size(); ++k)
            m_first[k] += m_first[k - 1];
        m_children.resize(n);
        std::vector<int> fill(m_first.begin(), m_first.end() - 1);
        for (size_t k = 0; k < n; ++k) {
            const int parent = m_regions[k].parent;
            const size_t slot = size_t(parent + 1);
            m_children[size_t(fill[slot]++)] = int(k);
        }
    }

    Node root() const { return {}; }
    Name name(const QString &text) const { return text; }

    template <class F>
    void forEachChild(const Node &node, F &&f) const
    {
        if (node.attribute != None)
            return;
        const size_t slot = size_t(node.index + 1);
        for (int k = m_first[slot]; k < m_first[slot + 1]; ++k)
            f(Node{m_children[size_t(k)]});
    }

    template <class F>
    void forEachDescendant(const Node &node, F &&f) const
    {
        if (node.attribute != None)
            return;
        std::vector<std::pair<int, int>> stack; // ranges of m_children still to visit
        const size_t slot = size_t(node.index + 1);
        stack.emplace_back(m_first[slot], m_first[slot + 1]);
        while (!stack.empty()) {
            auto &[next, end] = stack.back();
            if (next == end) {
                stack.pop_back();
                continue;
            }
            const int child = m_children[size_t(next++)];
            f(Node{child});
            const size_t childSlot = size_t(child + 1);
            if (m_first[childSlot + 1] > m_first[childSlot])
                stack.emplace_back(m_first[childSlot], m_first[childSlot + 1]);
        }
    }

    bool nameIs(const Node &node, const Name &name) const
    {
        if (node.index < 0 || node.attribute != None)
            return false;
        const QString &own = m_regions[size_t(node.index)].name;
        return own == name || baseName(own) == name;
    }

    bool isArray(const Node &) const { return false; }
    bool isElement(const Node &node) const { return node.index >= 0 && node.attribute == None; }

    std::optional<Node> attribute(const Node &node, const Name &name) const
    {
        if (!isElement(node))
            return std::nullopt;
        if (name == QLatin1String("offset") || name == QLatin1String("start"))
            return Node{node.index, Offset};
        if (name == QLatin1String("size") || name == QLatin1String("length"))
            return Node{node.index, Size};
        if (name == QLatin1String("end"))
            return Node{node.index, End};
        if (name == QLatin1String("type"))
            return Node{node.index, Type};
        return std::nullopt;
    }

    std::optional<Node> text(const Node &node) const
    {
        if (!isElement(node))
            return std::nullopt;
        return node;
    }

    Literal value(const Node &node) const
    {
        if (node.index < 0)
            return {};
        const BinaryRegion &region = m_regions[size_t(node.index)];
        const auto number = [](qint64 n) { return Literal{Literal::Type::Number, QString::number(n), double(n)}; };
        switch (node.attribute) {
        case Offset: return number(region.start);
        case Size: return number(region.end - region.start);
        case End: return number(region.end);
        case Type: return {Literal::Type::String, region.type, 0};
        default: break;
        }
        if (!region.field)
            return {};
        return valueOf(region);
    }

    qint64 order(const Node &node) const { return qint64(node.index + 1) * 8 + node.attribute; }

private:
    const std::vector<BinaryRegion> &m_regions;
    std::vector<int> m_first;    // per parent slot (index + 1): where its children start in m_children
    std::vector<int> m_children;
};

} // namespace

Literal valueOf(const BinaryRegion &region)
{
    QString text = region.value.trimmed();
    // "42 (0x2A)", "DEFLATED (8)", "0x1F (31)": the part before the parentheses.
    static const QRegularExpression withNumber(QStringLiteral("^(.*\\S)\\s+\\((-?\\d+|0x[0-9A-Fa-f]+|-?[0-9.eE+-]+)\\)$"));
    if (const QRegularExpressionMatch match = withNumber.match(text); match.hasMatch())
        text = match.captured(1);
    if (text.size() >= 2 && text.startsWith(QLatin1Char('"')) && text.endsWith(QLatin1Char('"')))
        return {Literal::Type::String, text.mid(1, text.size() - 2), 0};
    if (text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        bool ok = false;
        const quint64 value = text.mid(2).toULongLong(&ok, 16);
        if (ok)
            return {Literal::Type::Number, text, double(value)};
    }
    return ValuePath::plainValue(text);
}

std::vector<Match> run(const BinaryStructure &structure, const ValuePath::Query &query, std::stop_token stop)
{
    const Model model(structure);
    std::vector<Match> matches;
    for (const Ref &node : ValuePath::evaluate(model, query, stop)) {
        if (node.index < 0)
            continue;
        const BinaryRegion &region = structure.regions[size_t(node.index)];
        matches.push_back({node.index, region.start, region.end});
    }
    // Attributes and texts of one part are one match.
    matches.erase(std::unique(matches.begin(), matches.end(), [](const Match &a, const Match &b) { return a.region == b.region; }),
                  matches.end());
    return matches;
}

QString pathOf(const BinaryStructure &structure, int region)
{
    QStringList names;
    for (int k = region; k >= 0 && size_t(k) < structure.regions.size(); k = structure.regions[size_t(k)].parent)
        names.prepend(structure.regions[size_t(k)].name);
    return QLatin1Char('/') + names.join(QLatin1Char('/'));
}

} // namespace wplus::BinaryQuery
