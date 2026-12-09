#include "editor/StructureQuery.h"
#include "editor/StructureChildren.h"
#include "editor/StructureValues.h"


#include <algorithm>
#include <cstring>

namespace wplus::StructureQuery {

namespace {

using ValuePath::Literal;
using Kind = StructureNode::Kind;

bool isBlank(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool sameIgnoringCase(QByteArrayView a, QByteArrayView b)
{
    if (a.size() != b.size())
        return false;
    for (qsizetype i = 0; i < a.size(); ++i) {
        char x = a[i];
        char y = b[i];
        if (x >= 'A' && x <= 'Z')
            x = char(x + 32);
        if (y >= 'A' && y <= 'Z')
            y = char(y + 32);
        if (x != y)
            return false;
    }
    return true;
}

using StructureValues::decodeEntities;
using StructureValues::unquoted;

struct Ref
{
    int index = -1; // -1: the virtual root above the top-level nodes
    bool text = false;
};

struct Name
{
    QByteArray bytes;
    QString string;
};

class TreeModel
{
public:
    using Node = Ref;
    using Name = StructureQuery::Name;
    static constexpr bool kOrdered = true;

    TreeModel(const StructureTree &tree, QByteArrayView text, const ValuePath::Query &query, const Options &options)
        : m_nodes(tree.nodes)
        , m_text(text)
        , m_options(options)
        , m_children(tree.nodes)
    {
        for (const StructureNode &node : m_nodes) {
            if (node.kind == Kind::Element) {
                m_xml = true;
                break;
            }
        }
        // JSONPath: "$" is the document's single object or array (JSON, YAML); else (INI, several
        // values) the virtual root above the top-level nodes. XPath: always the document.
        if (query.language == ValuePath::Query::Language::JsonPath && m_children.count(-1) == 1) {
            const int top = *m_children.begin(-1);
            if (m_nodes[size_t(top)].kind == Kind::Object || m_nodes[size_t(top)].kind == Kind::Array)
                m_root = top;
        }
    }

    Node root() const { return {m_root}; }

    Name name(const QString &text) const
    {
        return {m_options.encode ? m_options.encode(text) : text.toUtf8(), text};
    }

    template <class F>
    void forEachChild(const Node &node, F &&f) const
    {
        if (node.text)
            return;
        for (const int *child = m_children.begin(node.index); child != m_children.end(node.index); ++child)
            f(Node{*child});
    }

    template <class F>
    void forEachDescendant(const Node &node, F &&f) const
    {
        if (node.text)
            return;
        // Pre-order without recursion: deep documents must not overflow the stack.
        std::vector<std::pair<const int *, const int *>> stack; // the children still to visit
        stack.emplace_back(m_children.begin(node.index), m_children.end(node.index));
        while (!stack.empty()) {
            auto &[next, end] = stack.back();
            if (next == end) {
                stack.pop_back();
                continue;
            }
            const int child = *next++;
            f(Node{child});
            if (m_children.count(child) > 0)
                stack.emplace_back(m_children.begin(child), m_children.end(child));
        }
    }

    bool nameIs(const Node &node, const Name &name) const
    {
        if (node.index < 0 || node.text)
            return false;
        const StructureNode &s = m_nodes[size_t(node.index)];
        if (s.nameStart < 0 || s.nameStart + s.nameLength > m_text.size())
            return false;
        QByteArrayView raw = m_text.mid(s.nameStart, s.nameLength);
        if (m_xml) {
            if (const qsizetype colon = raw.lastIndexOf(':'); colon >= 0)
                raw = raw.mid(colon + 1); // local names
            return m_options.caseInsensitiveNames ? sameIgnoringCase(raw, name.bytes) : raw == QByteArrayView(name.bytes);
        }
        if (raw == QByteArrayView(name.bytes))
            return true;
        // A JSON key with escapes ("café"): compare the decoded text.
        if (raw.contains('\\')) {
            if (const auto key = unquoted(QLatin1Char('"') + decode(raw) + QLatin1Char('"')))
                return *key == name.string;
        }
        return false;
    }

    bool isArray(const Node &node) const { return node.index >= 0 && !node.text && m_nodes[size_t(node.index)].kind == Kind::Array; }

    bool isElement(const Node &node) const
    {
        return node.index >= 0 && !node.text && !(m_xml && m_nodes[size_t(node.index)].kind == Kind::Scalar);
    }

    std::optional<Node> attribute(const Node &node, const Name &name) const
    {
        if (!m_xml || !isElement(node))
            return std::nullopt;
        std::optional<Node> found;
        forEachChild(node, [&](const Node &child) {
            if (!found && m_nodes[size_t(child.index)].kind == Kind::Scalar && nameIs(child, name))
                found = child;
        });
        return found;
    }

    std::optional<Node> text(const Node &node) const
    {
        if (!m_xml || !isElement(node))
            return std::nullopt;
        return Node{node.index, true};
    }

    Literal value(const Node &node) const
    {
        if (node.index < 0)
            return {};
        const StructureNode &s = m_nodes[size_t(node.index)];
        if (m_xml && (node.text || s.kind == Kind::Element)) {
            // The text inside the element, without the tags of its children.
            const auto [start, end] = contentRange(node.index);
            QByteArray bytes;
            bytes.reserve(end - start);
            bool inTag = false;
            for (qint64 i = start; i < end; ++i) {
                const char c = m_text[i];
                if (c == '<')
                    inTag = true;
                else if (c == '>')
                    inTag = false;
                else if (!inTag)
                    bytes += c;
            }
            return {Literal::Type::String, decodeEntities(decode(bytes)).trimmed(), 0};
        }
        if (s.kind != Kind::Scalar)
            return {};
        const auto [start, end] = StructureValues::valueRange(s, m_text);
        const QString raw = decode(m_text.mid(start, end - start)).trimmed();
        if (const auto text = unquoted(raw))
            return {Literal::Type::String, m_xml ? decodeEntities(*text) : *text, 0};
        return m_xml ? Literal{Literal::Type::String, decodeEntities(raw), 0} : ValuePath::plainValue(raw);
    }

    qint64 order(const Node &node) const { return qint64(node.index + 1) * 2 + (node.text ? 1 : 0); }

    // The range a match marks: the node, or the text of an element.
    Match match(const Node &node) const
    {
        const StructureNode &s = m_nodes[size_t(node.index)];
        if (node.text) {
            const auto [start, end] = contentRange(node.index);
            return {start, end, node.index};
        }
        return {s.start, s.end, node.index};
    }

private:
    QString decode(QByteArrayView bytes) const
    {
        return m_options.decode ? m_options.decode(bytes) : QString::fromUtf8(bytes);
    }

    std::pair<qint64, qint64> contentRange(int index) const
    {
        return StructureValues::elementContent(m_nodes, m_children, m_text, index);
    }

    const std::vector<StructureNode> &m_nodes;
    QByteArrayView m_text;
    const Options &m_options;
    StructureChildren m_children;
    int m_root = -1;
    bool m_xml = false;
};

} // namespace

std::vector<Match> run(const StructureTree &tree, QByteArrayView text, const ValuePath::Query &query, const Options &options,
                       std::stop_token stop)
{
    const TreeModel model(tree, text, query, options);
    std::vector<Match> matches;
    for (const Ref &node : ValuePath::evaluate(model, query, stop)) {
        if (node.index >= 0) // not the virtual root ("$" of an INI file)
            matches.push_back(model.match(node));
    }
    return matches;
}

} // namespace wplus::StructureQuery
