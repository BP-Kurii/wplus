#include "editor/XmlSchema.h"
#include "editor/StructureChildren.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <QXmlStreamReader>

#include <algorithm>
#include <climits>
#include <set>

namespace wplus::XmlSchema {

namespace {

class Text
{
    Q_DECLARE_TR_FUNCTIONS(wplus::XmlSchema)
};

using Kind = StructureNode::Kind;

const QString kXs = QStringLiteral("http://www.w3.org/2001/XMLSchema");
constexpr int kMaxDepth = 64;
constexpr size_t kMaxSteps = 3'000'000;

} // namespace

// ---------------------------------------------------------------- the parsed XSD

struct Node
{
    QString local; // xs:element -> "element"
    QHash<QString, QString> attributes;
    QHash<QString, QString> prefixes; // namespace declarations on this element ("" = default)
    std::vector<std::unique_ptr<Node>> children;
    QString documentation; // xs:annotation/xs:documentation of this declaration
    const Node *parent = nullptr;
    const Document *document = nullptr;

    QString attr(const char *name) const { return attributes.value(QLatin1String(name)); }
    bool has(const char *name) const { return attributes.contains(QLatin1String(name)); }
    const Node *child(const char *name) const
    {
        for (const auto &c : children)
            if (c->local == QLatin1String(name))
                return c.get();
        return nullptr;
    }
};

struct Document
{
    QString uri;
    QString targetNamespace;
    bool qualifiedElements = false;
    std::unique_ptr<Node> root;
};

namespace {

struct QName
{
    QString ns;
    QString local;
};

QString keyOf(char kind, const QString &ns, const QString &local)
{
    return QString(QLatin1Char(kind)) + QLatin1Char('|') + ns + QLatin1Char('|') + local;
}

// "xs:string" in the scope of `node`.
QName resolveQName(const Node *node, const QString &qname)
{
    const qsizetype colon = qname.indexOf(QLatin1Char(':'));
    const QString prefix = colon < 0 ? QString() : qname.left(colon);
    const QString local = colon < 0 ? qname : qname.mid(colon + 1);
    for (const Node *n = node; n; n = n->parent) {
        const auto it = n->prefixes.find(prefix);
        if (it != n->prefixes.end())
            return {it.value(), local};
    }
    if (prefix == QLatin1String("xml"))
        return {QStringLiteral("http://www.w3.org/XML/1998/namespace"), local};
    return {QString(), local};
}

std::unique_ptr<Document> parseXsd(const QString &uri, const QByteArray &xsd, QString *error)
{
    auto document = std::make_unique<Document>();
    document->uri = uri;
    QXmlStreamReader reader(xsd);
    std::vector<Node *> stack;
    int foreign = 0;          // depth inside elements that are not XSD (appinfo content ...)
    QString *documentation = nullptr;
    int documentationDepth = 0;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            if (documentation) {
                ++documentationDepth; // markup inside xs:documentation: its text counts
                continue;
            }
            if (foreign > 0 || reader.namespaceUri() != kXs) {
                ++foreign;
                continue;
            }
            auto node = std::make_unique<Node>();
            node->local = reader.name().toString();
            for (const QXmlStreamAttribute &a : reader.attributes())
                node->attributes.insert(a.name().toString(), a.value().toString());
            for (const QXmlStreamNamespaceDeclaration &d : reader.namespaceDeclarations())
                node->prefixes.insert(d.prefix().toString(), d.namespaceUri().toString());
            node->parent = stack.empty() ? nullptr : stack.back();
            node->document = document.get();
            Node *raw = node.get();
            if (raw->local == QLatin1String("documentation") && stack.size() >= 2 && stack.back()->local == QLatin1String("annotation")) {
                // the declaration the annotation belongs to gets the text
                Node *owner = stack[stack.size() - 2];
                documentation = owner->documentation.isEmpty() ? &owner->documentation : nullptr;
                documentationDepth = 1;
                if (!documentation)
                    documentation = &raw->documentation; // only the first documentation counts
            }
            if (stack.empty())
                document->root = std::move(node);
            else
                stack.back()->children.push_back(std::move(node));
            stack.push_back(raw);
        } else if (reader.isEndElement()) {
            if (documentation && --documentationDepth > 0)
                continue;
            if (documentation && documentationDepth == 0) {
                *documentation = documentation->simplified();
                documentation = nullptr;
                stack.pop_back();
                continue;
            }
            if (foreign > 0) {
                --foreign;
                continue;
            }
            if (!stack.empty())
                stack.pop_back();
        } else if (reader.isCharacters() && documentation) {
            *documentation += reader.text();
        }
    }
    if (reader.hasError() || !document->root || document->root->local != QLatin1String("schema")) {
        if (error)
            *error = reader.hasError() ? reader.errorString() : Text::tr("This is no XML Schema (XSD).");
        return nullptr;
    }
    document->targetNamespace = document->root->attr("targetNamespace");
    document->qualifiedElements = document->root->attr("elementFormDefault") == QLatin1String("qualified");
    return document;
}

} // namespace

// ---------------------------------------------------------------- Bundle

bool Bundle::add(const QString &uri, const QByteArray &xsd, QString *error)
{
    std::unique_ptr<Document> parsed = parseXsd(uri, xsd, error);
    if (!parsed)
        return false;
    // An include without a namespace takes the namespace of the schema that includes it.
    if (parsed->targetNamespace.isEmpty() && !documents.empty())
        parsed->targetNamespace = documents.front()->targetNamespace;
    std::shared_ptr<const Document> document(std::move(parsed));
    documents.push_back(document);
    const QString ns = anyNamespace ? QString() : document->targetNamespace;
    for (const auto &child : document->root->children) {
        const QString name = child->attr("name");
        char kind = 0;
        if (child->local == QLatin1String("element"))
            kind = 'e';
        else if (child->local == QLatin1String("complexType") || child->local == QLatin1String("simpleType"))
            kind = 't';
        else if (child->local == QLatin1String("group"))
            kind = 'g';
        else if (child->local == QLatin1String("attribute"))
            kind = 'a';
        else if (child->local == QLatin1String("attributeGroup"))
            kind = 'b';
        if (kind && !name.isEmpty() && !globals.contains(keyOf(kind, ns, name)))
            globals.insert(keyOf(kind, ns, name), child.get());
        if (kind == 'e' && child->has("substitutionGroup")) {
            const QName head = resolveQName(child.get(), child->attr("substitutionGroup"));
            members[keyOf('e', anyNamespace ? QString() : head.ns, head.local)].push_back(child.get());
        }
    }
    return true;
}

bool Bundle::contains(const QString &uri) const
{
    return std::any_of(documents.begin(), documents.end(), [&](const auto &d) { return d->uri == uri; });
}

QStringList Bundle::missing() const
{
    QStringList out;
    for (const auto &document : documents) {
        for (const auto &child : document->root->children) {
            if (child->local != QLatin1String("include") && child->local != QLatin1String("import"))
                continue;
            QString location = child->attr("schemaLocation");
            if (location.isEmpty())
                continue;
            location.replace(QLatin1Char('\\'), QLatin1Char('/')); // MSBuild: "MSBuild\Microsoft.Build.CommonTypes.xsd"
            const QString uri = QUrl(document->uri).resolved(QUrl(location)).toString();
            if (!contains(uri) && !out.contains(uri))
                out << uri;
        }
    }
    return out;
}

// ---------------------------------------------------------------- checking

namespace {

struct Type
{
    const Node *node = nullptr; // complexType or simpleType
    QString builtin;            // e.g. "int"; "anyType" when unknown
    bool isComplex() const { return node && node->local == QLatin1String("complexType"); }
};

// What a complex type allows, with its base types folded in.
struct Content
{
    std::vector<const Node *> particles; // in sequence
    std::vector<const Node *> attributes;
    bool anyAttribute = false;
    bool mixed = false;
    bool simple = false; // simpleContent: text of `textType`
    bool anything = false;
    Type textType;
};

QString shorten(const QString &text)
{
    const qsizetype dot = text.indexOf(QLatin1String(". "));
    return (dot > 0 ? text.left(dot + 1) : text).left(140);
}

class Walker
{
public:
    Walker(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, const StructureValues::Decode &decode)
        : m_bundle(bundle)
        , m_nodes(tree.nodes)
        , m_text(text)
        , m_decode(decode)
        , m_children(tree.nodes)
    {
    }

    std::vector<SyntaxError> issues;

    // ---------------------------------------------------------------- the document

    int rootElement() const
    {
        for (const int *n = m_children.begin(-1); n != m_children.end(-1); ++n)
            if (m_nodes[size_t(*n)].kind == Kind::Element)
                return *n;
        return -1;
    }
    QString rawName(int node) const { return StructureValues::key(m_nodes[size_t(node)], m_text, m_decode); }
    QString attributeValue(int node) const
    {
        const auto [start, end] = StructureValues::valueRange(m_nodes[size_t(node)], m_text);
        const QString raw = m_decode ? m_decode(m_text.mid(start, end - start)) : QString::fromUtf8(m_text.mid(start, end - start));
        return StructureValues::decodeEntities(StructureValues::unquoted(raw.trimmed()).value_or(raw.trimmed()));
    }
    // The attributes come first among an element's children (they are in its start tag).
    std::vector<int> attributesOf(int element) const
    {
        std::vector<int> out;
        for (const int *c = m_children.begin(element); c != m_children.end(element) && m_nodes[size_t(*c)].kind == Kind::Scalar; ++c)
            out.push_back(*c);
        return out;
    }
    std::vector<int> elementsOf(int element) const
    {
        std::vector<int> out;
        for (const int *c = m_children.begin(element); c != m_children.end(element); ++c)
            if (m_nodes[size_t(*c)].kind == Kind::Element)
                out.push_back(*c);
        return out;
    }
    // The namespace of `prefix` where `element` stands.
    QString namespaceOf(int element, const QString &prefix) const
    {
        for (int e = element; e >= 0; e = m_nodes[size_t(e)].parent) {
            const QHash<QString, QString> &declared = declarationsOf(e);
            if (const auto it = declared.find(prefix); it != declared.end())
                return it.value();
        }
        return {};
    }
    // The namespace declarations of an element ("" = default), read once.
    const QHash<QString, QString> &declarationsOf(int element) const
    {
        auto it = m_declarations.find(element);
        if (it != m_declarations.end())
            return it.value();
        QHash<QString, QString> declared;
        for (const int a : attributesOf(element)) {
            const QString raw = rawName(a);
            if (raw == QLatin1String("xmlns"))
                declared.insert(QString(), attributeValue(a));
            else if (raw.startsWith(QLatin1String("xmlns:")))
                declared.insert(raw.mid(6), attributeValue(a));
        }
        return m_declarations.insert(element, declared).value();
    }
    QName instanceName(int element, const QString &raw) const
    {
        const qsizetype colon = raw.indexOf(QLatin1Char(':'));
        return {namespaceOf(element, colon < 0 ? QString() : raw.left(colon)), colon < 0 ? raw : raw.mid(colon + 1)};
    }
    QName nameOf(int element) const { return instanceName(element, rawName(element)); }

    void issue(int node, const QString &message, bool key = true)
    {
        if (issues.size() >= kMaxIssues)
            return;
        const StructureNode &s = m_nodes[size_t(node)];
        if (!key && s.kind == Kind::Scalar) { // an attribute's value
            const auto [start, end] = StructureValues::valueRange(s, m_text);
            issues.push_back({start, std::max<qint64>(1, end - start), message, SyntaxError::Severity::Warning});
        } else if (key && s.nameStart >= 0)
            issues.push_back({s.nameStart, s.nameLength, message, SyntaxError::Severity::Warning});
        else
            issues.push_back({s.start, std::max<qint64>(1, s.end - s.start), message, SyntaxError::Severity::Warning});
    }

    // ---------------------------------------------------------------- the schema

    const Node *global(char kind, const QName &name) const
    {
        return static_cast<const Node *>(m_bundle.globals.value(keyOf(kind, m_bundle.anyNamespace ? QString() : name.ns, name.local)));
    }
    bool sameName(const QName &a, const QName &b) const { return a.local == b.local && (m_bundle.anyNamespace || a.ns == b.ns); }
    bool isGlobal(const Node *declaration) const { return declaration->parent && declaration->parent->local == QLatin1String("schema"); }

    // An xs:element particle: its declaration (a ref: the global one).
    const Node *declarationOf(const Node *particle) const
    {
        if (particle->has("ref"))
            return global('e', resolveQName(particle, particle->attr("ref")));
        return particle;
    }
    QName declaredName(const Node *declaration) const
    {
        const Document *d = declaration->document;
        const QString form = declaration->attr("form");
        const bool qualified = isGlobal(declaration) || form == QLatin1String("qualified")
                               || (form.isEmpty() && d->qualifiedElements);
        return {qualified ? d->targetNamespace : QString(), declaration->attr("name")};
    }
    Type resolveType(const Node *context, const QString &qname) const
    {
        const QName name = resolveQName(context, qname);
        if (name.ns == kXs)
            return {nullptr, name.local};
        if (const Node *type = global('t', name))
            return {type, {}};
        return {nullptr, QStringLiteral("anyType")};
    }
    Type typeOf(const Node *declaration, int depth = 0) const
    {
        if (!declaration || depth > 8)
            return {nullptr, QStringLiteral("anyType")};
        if (const Node *c = declaration->child("complexType"))
            return {c, {}};
        if (const Node *s = declaration->child("simpleType"))
            return {s, {}};
        if (declaration->has("type"))
            return resolveType(declaration, declaration->attr("type"));
        if (declaration->has("substitutionGroup")) // the head's type
            return typeOf(global('e', resolveQName(declaration, declaration->attr("substitutionGroup"))), depth + 1);
        return {nullptr, QStringLiteral("anyType")};
    }
    QString documentationOf(const Node *declaration) const
    {
        if (!declaration)
            return {};
        if (!declaration->documentation.isEmpty())
            return declaration->documentation;
        const Type type = typeOf(declaration);
        return type.node ? type.node->documentation : QString();
    }
    QString typeName(const Node *declaration) const
    {
        if (!declaration)
            return {};
        if (declaration->has("type"))
            return declaration->attr("type");
        return {};
    }

    void collectAttributes(const Node *node, Content &content, int depth) const
    {
        if (depth > 16)
            return;
        for (const auto &child : node->children) {
            if (child->local == QLatin1String("attribute"))
                content.attributes.push_back(child.get());
            else if (child->local == QLatin1String("anyAttribute"))
                content.anyAttribute = true;
            else if (child->local == QLatin1String("attributeGroup") && child->has("ref")) {
                if (const Node *group = global('b', resolveQName(child.get(), child->attr("ref"))))
                    collectAttributes(group, content, depth + 1);
            }
        }
    }
    static const Node *firstParticle(const Node *node)
    {
        for (const auto &child : node->children) {
            const QString &l = child->local;
            if (l == QLatin1String("sequence") || l == QLatin1String("choice") || l == QLatin1String("all") || l == QLatin1String("group"))
                return child.get();
        }
        return nullptr;
    }
    Content contentOf(const Type &type, int depth = 0)
    {
        Content content;
        if (!type.isComplex()) {
            if (type.builtin == QLatin1String("anyType") || (!type.node && type.builtin.isEmpty())) {
                content.anything = true;
                return content;
            }
            content.simple = true; // an element of a simple type: text only
            content.textType = type;
            return content;
        }
        if (depth > 16) {
            content.anything = true;
            return content;
        }
        if (const auto it = m_content.find(type.node); it != m_content.end())
            return it.value();
        const Node *ct = type.node;
        content.mixed = ct->attr("mixed") == QLatin1String("true");
        if (const Node *sc = ct->child("simpleContent")) {
            content.simple = true;
            const Node *derivation = sc->child("extension") ? sc->child("extension") : sc->child("restriction");
            if (derivation) {
                const Type base = resolveType(derivation, derivation->attr("base"));
                if (base.isComplex()) {
                    const Content inherited = contentOf(base, depth + 1);
                    content.textType = inherited.textType;
                    content.attributes = inherited.attributes;
                    content.anyAttribute = inherited.anyAttribute;
                } else {
                    content.textType = derivation->child("simpleType") ? Type{derivation->child("simpleType"), {}} : base;
                }
                collectAttributes(derivation, content, 0);
            }
        } else if (const Node *cc = ct->child("complexContent")) {
            content.mixed = content.mixed || cc->attr("mixed") == QLatin1String("true");
            const Node *extension = cc->child("extension");
            const Node *derivation = extension ? extension : cc->child("restriction");
            if (derivation) {
                const Type base = resolveType(derivation, derivation->attr("base"));
                const Content inherited = contentOf(base, depth + 1);
                if (inherited.anything && extension) {
                    content.anything = true;
                } else {
                    if (extension)
                        content.particles = inherited.particles;
                    content.attributes = inherited.attributes; // a restriction keeps the base's attributes too (simplified)
                    content.anyAttribute = inherited.anyAttribute;
                    content.mixed = content.mixed || inherited.mixed;
                }
                if (const Node *own = firstParticle(derivation))
                    content.particles.push_back(own);
                collectAttributes(derivation, content, 0);
            }
        } else {
            if (const Node *own = firstParticle(ct))
                content.particles.push_back(own);
            collectAttributes(ct, content, 0);
        }
        m_content.insert(type.node, content);
        return content;
    }

    // ---------------------------------------------------------------- content models

    static int minOccurs(const Node *p) { return p->has("minOccurs") ? p->attr("minOccurs").toInt() : 1; }
    static int maxOccurs(const Node *p)
    {
        if (!p->has("maxOccurs"))
            return 1;
        return p->attr("maxOccurs") == QLatin1String("unbounded") ? INT_MAX : p->attr("maxOccurs").toInt();
    }

    // What an element particle accepts, worked out once per particle.
    struct Accepts
    {
        const Node *declaration = nullptr;
        QString key;            // nameKey of the declared name
        bool global = false;
        bool abstract = false;
        QString missingRef;     // a ref to a document that is not loaded: its local name
    };
    const Accepts &acceptsOf(const Node *particle) const
    {
        auto it = m_accepts.find(particle);
        if (it != m_accepts.end())
            return it.value();
        Accepts a;
        a.declaration = declarationOf(particle);
        if (a.declaration) {
            a.key = nameKey(declaredName(a.declaration));
            a.global = isGlobal(a.declaration);
            a.abstract = a.declaration->attr("abstract") == QLatin1String("true");
        } else if (particle->has("ref")) {
            a.missingRef = resolveQName(particle, particle->attr("ref")).local;
        }
        return m_accepts.insert(particle, a).value();
    }
    // Can a child with name key `key` (nameKey) stand where element particle `particle` is?
    bool elementFits(const Node *particle, const QString &key) const
    {
        const Accepts &a = acceptsOf(particle);
        if (!a.declaration)
            return !a.missingRef.isEmpty() && key.section(QLatin1Char('|'), -1) == a.missingRef;
        if (a.key == key)
            return true;
        if (!a.global)
            return false;
        if (memberNames(a.declaration).contains(key))
            return true;
        // An abstract head accepts what the schema does not know (MSBuild's own properties).
        if (!a.abstract)
            return false;
        auto known = m_knownGlobal.find(key);
        if (known == m_knownGlobal.end())
            known = m_knownGlobal.insert(key, m_bundle.globals.contains(QStringLiteral("e|") + (m_bundle.anyNamespace ? QStringLiteral("|") + key : key)));
        return !known.value();
    }
    bool elementFits(const Node *particle, const QName &name) const { return elementFits(particle, nameKey(name)); }
    QString nameKey(const QName &name) const { return m_bundle.anyNamespace ? name.local : name.ns + QLatin1Char('|') + name.local; }
    // The names of all members of a head's substitution group (also members of members), once.
    const QSet<QString> &memberNames(const Node *head) const
    {
        auto it = m_members.find(head);
        if (it != m_members.end())
            return it.value();
        QSet<QString> names;
        std::vector<const Node *> pending{head};
        QSet<const Node *> visited{head};
        while (!pending.empty()) {
            const Node *current = pending.back();
            pending.pop_back();
            const QName key = declaredName(current);
            for (const void *m : m_bundle.members.value(keyOf('e', m_bundle.anyNamespace ? QString() : key.ns, key.local))) {
                const Node *member = static_cast<const Node *>(m);
                names.insert(nameKey(declaredName(member)));
                if (!visited.contains(member)) {
                    visited.insert(member);
                    pending.push_back(member);
                }
            }
        }
        return m_members.insert(head, names).value();
    }

    struct Match
    {
        explicit Match(const std::vector<QString> &k)
            : keys(k)
        {
        }
        const std::vector<QString> &keys; // nameKey of each child
        int furthest = -1;
        std::vector<const Node *> expected; // particles tried at `furthest`; made into text only for a message
        QHash<QPair<const Node *, int>, std::vector<int>> memo;
    };

    void expect(Match &m, int position, const Node *particle) const
    {
        if (position > m.furthest) {
            m.furthest = position;
            m.expected.clear();
        }
        if (position == m.furthest && particle && std::find(m.expected.begin(), m.expected.end(), particle) == m.expected.end())
            m.expected.push_back(particle);
    }
    QString expectedText(const Match &m) const
    {
        QStringList names;
        for (const Node *p : m.expected) {
            QString name;
            if (p->local == QLatin1String("any")) {
                name = Text::tr("any element");
            } else {
                const Node *declaration = declarationOf(p);
                name = QLatin1Char('<') + (declaration ? declaredName(declaration).local : p->attr("ref").section(QLatin1Char(':'), -1)) + QLatin1Char('>');
            }
            if (!names.contains(name))
                names << name;
        }
        return names.mid(0, 6).join(QStringLiteral(", ")) + (names.size() > 6 ? QStringLiteral(", …") : QString());
    }

    std::vector<int> once(const Node *p, int position, Match &m, int depth)
    {
        const int n = int(m.keys.size());
        const QString &l = p->local;
        if (l == QLatin1String("element")) {
            expect(m, position, p);
            if (position < n && elementFits(p, m.keys[size_t(position)]))
                return {position + 1};
            return {};
        }
        if (l == QLatin1String("any")) {
            if (position < n)
                return {position + 1};
            expect(m, position, p);
            return {};
        }
        if (l == QLatin1String("group")) {
            const Node *group = p->has("ref") ? global('g', resolveQName(p, p->attr("ref"))) : p;
            const Node *inner = group ? firstParticle(group) : nullptr;
            return inner ? match(inner, position, m, depth + 1) : std::vector<int>{position};
        }
        if (l == QLatin1String("sequence")) {
            std::vector<int> positions{position};
            for (const auto &child : p->children) {
                if (child->local == QLatin1String("annotation"))
                    continue;
                std::set<int> next;
                for (const int q : positions)
                    for (const int r : match(child.get(), q, m, depth + 1))
                        next.insert(r);
                positions.assign(next.begin(), next.end());
                if (positions.empty())
                    break;
            }
            return positions;
        }
        if (l == QLatin1String("choice")) {
            std::set<int> all;
            for (const auto &child : p->children) {
                if (child->local == QLatin1String("annotation"))
                    continue;
                for (const int r : match(child.get(), position, m, depth + 1))
                    all.insert(r);
            }
            return {all.begin(), all.end()};
        }
        if (l == QLatin1String("all")) { // each element once, in any order
            std::vector<const Node *> items;
            for (const auto &child : p->children)
                if (child->local == QLatin1String("element"))
                    items.push_back(child.get());
            std::vector<bool> used(items.size(), false);
            int at = position;
            for (bool advanced = true; advanced && at < n;) {
                advanced = false;
                for (size_t i = 0; i < items.size(); ++i) {
                    if (!used[i] && elementFits(items[i], m.keys[size_t(at)])) {
                        used[i] = true;
                        ++at;
                        advanced = true;
                        break;
                    }
                }
            }
            for (size_t i = 0; i < items.size(); ++i) {
                if (!used[i] && minOccurs(items[i]) > 0) {
                    expect(m, at, items[i]);
                    return {};
                }
            }
            if (at < n)
                expect(m, at, nullptr);
            return {at};
        }
        return {position};
    }

    // The positions after `p` (with its minOccurs/maxOccurs) matched from `position`.
    std::vector<int> match(const Node *p, int position, Match &m, int depth)
    {
        if (++m_steps > kMaxSteps || depth > kMaxDepth)
            return {};
        const auto key = qMakePair(p, position);
        if (const auto it = m.memo.find(key); it != m.memo.end())
            return it.value();
        const int low = minOccurs(p);
        const int high = maxOccurs(p);
        std::set<int> result;
        if (low == 0)
            result.insert(position);
        std::set<int> current{position};
        std::set<int> seen{position};
        const int n = int(m.keys.size());
        for (int k = 1; k <= high && !current.empty(); ++k) {
            std::set<int> next;
            for (const int q : current)
                for (const int r : once(p, q, m, depth))
                    next.insert(r);
            if (k >= low)
                result.insert(next.begin(), next.end());
            // Repetitions that do not move on add nothing.
            std::set<int> fresh;
            for (const int r : next)
                if (seen.insert(r).second || k < low)
                    fresh.insert(r);
            current = fresh;
            if (k > n + 1 && k >= low)
                break;
        }
        std::vector<int> out(result.begin(), result.end());
        m.memo.insert(key, out);
        return out;
    }

    // The declaration a child named `name` gets in content `content`, or nullptr.
    const Node *childDeclaration(const Content &content, const QName &name)
    {
        for (const Node *p : content.particles)
            if (const Node *found = findDeclaration(p, name, 0))
                return found;
        return nullptr;
    }
    const Node *findDeclaration(const Node *p, const QName &name, int depth)
    {
        if (depth > 32)
            return nullptr;
        if (p->local == QLatin1String("element")) {
            const Node *declaration = declarationOf(p);
            if (!declaration)
                return nullptr;
            if (sameName(declaredName(declaration), name))
                return declaration;
            if (isGlobal(declaration) && elementFits(p, name)) // a member of its substitution group
                return global('e', name);
            return nullptr;
        }
        if (p->local == QLatin1String("group") && p->has("ref")) {
            const Node *group = global('g', resolveQName(p, p->attr("ref")));
            const Node *inner = group ? firstParticle(group) : nullptr;
            return inner ? findDeclaration(inner, name, depth + 1) : nullptr;
        }
        for (const auto &child : p->children)
            if (const Node *found = findDeclaration(child.get(), name, depth + 1))
                return found;
        return nullptr;
    }
    // Every element a content allows (for completion).
    void allElements(const Node *p, std::vector<std::pair<const Node *, bool>> &out, bool required, int depth)
    {
        if (depth > 32)
            return;
        const bool here = required && minOccurs(p) > 0;
        if (p->local == QLatin1String("element")) {
            const Node *declaration = declarationOf(p);
            if (!declaration)
                return;
            if (declaration->attr("abstract") != QLatin1String("true"))
                out.emplace_back(declaration, here && p->parent && p->parent->local != QLatin1String("choice"));
            if (isGlobal(declaration)) {
                const QName head = declaredName(declaration);
                for (const void *m : m_bundle.members.value(keyOf('e', m_bundle.anyNamespace ? QString() : head.ns, head.local)))
                    out.emplace_back(static_cast<const Node *>(m), false);
            }
            return;
        }
        if (p->local == QLatin1String("group") && p->has("ref")) {
            const Node *group = global('g', resolveQName(p, p->attr("ref")));
            if (const Node *inner = group ? firstParticle(group) : nullptr)
                allElements(inner, out, here, depth + 1);
            return;
        }
        for (const auto &child : p->children)
            allElements(child.get(), out, here && p->local != QLatin1String("choice"), depth + 1);
    }

    // ---------------------------------------------------------------- values

    QString checkValue(const QString &raw, const Type &type, int depth = 0)
    {
        if (depth > 16)
            return {};
        if (!type.node)
            return checkBuiltin(raw, type.builtin);
        const Node *st = type.node;
        if (st->local != QLatin1String("simpleType"))
            return {};
        if (const Node *list = st->child("list")) {
            const Type item = list->has("itemType") ? resolveType(list, list->attr("itemType")) : Type{list->child("simpleType"), {}};
            for (const QString &part : raw.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts))
                if (const QString problem = checkValue(part, item, depth + 1); !problem.isEmpty())
                    return problem;
            return {};
        }
        if (const Node *u = st->child("union")) {
            std::vector<Type> types;
            for (const QString &member : u->attr("memberTypes").split(QLatin1Char(' '), Qt::SkipEmptyParts))
                types.push_back(resolveType(u, member));
            for (const auto &child : u->children)
                if (child->local == QLatin1String("simpleType"))
                    types.push_back({child.get(), {}});
            if (types.empty() || std::any_of(types.begin(), types.end(), [&](const Type &t) { return checkValue(raw, t, depth + 1).isEmpty(); }))
                return {};
            return Text::tr("\"%1\" fits none of the allowed types.").arg(raw);
        }
        const Node *r = st->child("restriction");
        if (!r)
            return {};
        const Type base = r->has("base") ? resolveType(r, r->attr("base")) : Type{r->child("simpleType"), {}};
        if (const QString problem = checkValue(raw, base, depth + 1); !problem.isEmpty())
            return problem;
        const QString value = base.builtin == QLatin1String("string") ? raw : raw.trimmed();
        QStringList allowed;
        bool patternFailed = false;
        QString pattern;
        bool numeric = false;
        const double number = value.toDouble(&numeric);
        for (const auto &facet : r->children) {
            const QString &f = facet->local;
            const QString v = facet->attr("value");
            if (f == QLatin1String("enumeration")) {
                allowed << v;
            } else if (f == QLatin1String("pattern")) {
                const QRegularExpression re(QStringLiteral("^(?:") + v + QStringLiteral(")$"));
                if (re.isValid() && !re.match(value).hasMatch()) {
                    patternFailed = true;
                    pattern = v;
                }
            } else if (f == QLatin1String("length") && value.size() != v.toInt()) {
                return Text::tr("The value must have exactly %n character(s).", nullptr, v.toInt());
            } else if (f == QLatin1String("minLength") && value.size() < v.toInt()) {
                return Text::tr("The value must have at least %n character(s).", nullptr, v.toInt());
            } else if (f == QLatin1String("maxLength") && value.size() > v.toInt()) {
                return Text::tr("The value may have at most %n character(s).", nullptr, v.toInt());
            } else if (numeric && f == QLatin1String("minInclusive") && number < v.toDouble()) {
                return Text::tr("The value must be at least %1.").arg(v);
            } else if (numeric && f == QLatin1String("maxInclusive") && number > v.toDouble()) {
                return Text::tr("The value must be at most %1.").arg(v);
            } else if (numeric && f == QLatin1String("minExclusive") && number <= v.toDouble()) {
                return Text::tr("The value must be greater than %1.").arg(v);
            } else if (numeric && f == QLatin1String("maxExclusive") && number >= v.toDouble()) {
                return Text::tr("The value must be less than %1.").arg(v);
            }
        }
        if (!allowed.isEmpty() && !allowed.contains(value)) {
            QStringList shown = allowed.mid(0, 8);
            if (allowed.size() > 8)
                shown << QStringLiteral("…");
            return Text::tr("Allowed values: %1.").arg(shown.join(QStringLiteral(", ")));
        }
        if (patternFailed)
            return Text::tr("The value does not match the pattern %1.").arg(pattern);
        return {};
    }

    static QString checkBuiltin(const QString &raw, const QString &type)
    {
        static const QHash<QString, QPair<double, double>> integers{
            {QStringLiteral("integer"), {-1e300, 1e300}},          {QStringLiteral("long"), {-9.2233720368547758e18, 9.2233720368547758e18}},
            {QStringLiteral("int"), {-2147483648.0, 2147483647.0}}, {QStringLiteral("short"), {-32768, 32767}},
            {QStringLiteral("byte"), {-128, 127}},                  {QStringLiteral("nonNegativeInteger"), {0, 1e300}},
            {QStringLiteral("positiveInteger"), {1, 1e300}},        {QStringLiteral("nonPositiveInteger"), {-1e300, 0}},
            {QStringLiteral("negativeInteger"), {-1e300, -1}},      {QStringLiteral("unsignedLong"), {0, 1.8446744073709552e19}},
            {QStringLiteral("unsignedInt"), {0, 4294967295.0}},     {QStringLiteral("unsignedShort"), {0, 65535}},
            {QStringLiteral("unsignedByte"), {0, 255}}};
        const QString value = raw.trimmed();
        const auto bad = [&] { return Text::tr("\"%1\" is no valid %2.").arg(value, type); };
        if (const auto it = integers.find(type); it != integers.end()) {
            static const QRegularExpression integer(QStringLiteral("^[+-]?\\d+$"));
            if (!integer.match(value).hasMatch())
                return bad();
            const double number = value.toDouble();
            return number < it->first || number > it->second ? bad() : QString();
        }
        if (type == QLatin1String("boolean"))
            return QStringList{QStringLiteral("true"), QStringLiteral("false"), QStringLiteral("1"), QStringLiteral("0")}.contains(value) ? QString() : bad();
        if (type == QLatin1String("decimal")) {
            static const QRegularExpression decimal(QStringLiteral("^[+-]?(\\d+(\\.\\d*)?|\\.\\d+)$"));
            return decimal.match(value).hasMatch() ? QString() : bad();
        }
        if (type == QLatin1String("double") || type == QLatin1String("float")) {
            static const QRegularExpression floating(QStringLiteral("^([+-]?(\\d+(\\.\\d*)?|\\.\\d+)([eE][+-]?\\d+)?|[+-]?INF|NaN)$"));
            return floating.match(value).hasMatch() ? QString() : bad();
        }
        static const QHash<QString, QRegularExpression> formats{
            {QStringLiteral("date"), QRegularExpression(QStringLiteral("^-?\\d{4,}-\\d{2}-\\d{2}(Z|[+-]\\d{2}:\\d{2})?$"))},
            {QStringLiteral("dateTime"), QRegularExpression(QStringLiteral("^-?\\d{4,}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2}(\\.\\d+)?(Z|[+-]\\d{2}:\\d{2})?$"))},
            {QStringLiteral("time"), QRegularExpression(QStringLiteral("^\\d{2}:\\d{2}:\\d{2}(\\.\\d+)?(Z|[+-]\\d{2}:\\d{2})?$"))},
            {QStringLiteral("duration"), QRegularExpression(QStringLiteral("^-?P(?=\\d|T\\d)(\\d+Y)?(\\d+M)?(\\d+D)?(T(\\d+H)?(\\d+M)?(\\d+(\\.\\d+)?S)?)?$"))}};
        if (const auto it = formats.find(type); it != formats.end())
            return it->match(value).hasMatch() ? QString() : bad();
        return {};
    }

    // ---------------------------------------------------------------- elements

    void checkElement(int element, const Node *declaration, int depth = 0)
    {
        if (depth > 200 || issues.size() >= kMaxIssues || m_steps > kMaxSteps)
            return;
        const QString name = rawName(element);
        const Content content = contentOf(typeOf(declaration));
        if (content.anything)
            return;
        // Attributes
        QStringList present;
        for (const int a : attributesOf(element)) {
            const QString raw = rawName(a);
            present << raw;
            if (raw == QLatin1String("xmlns") || raw.startsWith(QLatin1String("xmlns:")) || raw.startsWith(QLatin1String("xml:")))
                continue;
            const QName attributeName = raw.contains(QLatin1Char(':')) ? instanceName(element, raw) : QName{QString(), raw};
            if (attributeName.ns == QLatin1String("http://www.w3.org/2001/XMLSchema-instance"))
                continue; // xsi:schemaLocation, xsi:type, xsi:nil
            const Node *attribute = attributeDeclaration(content, attributeName.local);
            if (!attribute) {
                if (!content.anyAttribute && !m_bundle.lenientAttributes)
                    issue(a, Text::tr("The attribute \"%1\" is not allowed in <%2>.").arg(raw, name));
                continue;
            }
            const QString value = attributeValue(a);
            if (attribute->has("fixed") && value != attribute->attr("fixed"))
                issue(a, Text::tr("The value must be %1.").arg(attribute->attr("fixed")), false);
            else if (const QString problem = checkValue(value, attributeType(attribute)); !problem.isEmpty())
                issue(a, problem, false);
        }
        for (const Node *attribute : content.attributes) {
            if (attribute->attr("use") != QLatin1String("required"))
                continue;
            const QString attributeName = attributeNameOf(attribute);
            if (!present.contains(attributeName))
                issue(element, Text::tr("The attribute \"%1\" is missing.").arg(attributeName));
        }
        // Text and children
        const std::vector<int> children = elementsOf(element);
        if (content.simple) {
            if (!children.empty())
                issue(children.front(), Text::tr("No child elements are allowed in <%1>.").arg(name));
            else if (const QString problem = checkValue(StructureValues::ownText(m_nodes, m_children, m_text, element, m_decode), content.textType);
                     !problem.isEmpty())
                issue(element, problem);
            return;
        }
        if (!content.mixed && !StructureValues::ownText(m_nodes, m_children, m_text, element, m_decode).trimmed().isEmpty())
            issue(element, Text::tr("Text is not allowed in <%1>.").arg(name));
        std::vector<QName> names;
        std::vector<QString> keys;
        for (const int child : children) {
            names.push_back(nameOf(child));
            keys.push_back(nameKey(names.back()));
        }
        if (content.particles.empty()) {
            if (!children.empty())
                issue(children.front(), Text::tr("No child elements are allowed in <%1>.").arg(name));
            return;
        }
        Match m{keys};
        std::vector<int> positions{0};
        for (const Node *particle : content.particles) {
            std::set<int> next;
            for (const int q : positions)
                for (const int r : match(particle, q, m, 0))
                    next.insert(r);
            positions.assign(next.begin(), next.end());
        }
        const int n = int(names.size());
        if (std::find(positions.begin(), positions.end(), n) == positions.end()) {
            const QString expected = expectedText(m);
            if (m.furthest >= 0 && m.furthest < n) {
                const int child = children[size_t(m.furthest)];
                issue(child, expected.isEmpty() ? Text::tr("The element <%1> is not allowed here.").arg(rawName(child))
                                                : Text::tr("The element <%1> is not allowed here. Expected: %2.").arg(rawName(child), expected));
            } else {
                issue(element, Text::tr("Missing in <%1>: %2.").arg(name, expected.isEmpty() ? Text::tr("more elements") : expected));
            }
        }
        for (size_t i = 0; i < children.size(); ++i) {
            if (const Node *child = childDeclaration(content, names[i]))
                checkElement(children[i], child, depth + 1);
        }
    }

    QString attributeNameOf(const Node *attribute) const
    {
        if (attribute->has("ref")) {
            const QName ref = resolveQName(attribute, attribute->attr("ref"));
            const Node *declaration = global('a', ref);
            return declaration ? declaration->attr("name") : ref.local;
        }
        return attribute->attr("name");
    }
    const Node *attributeDeclaration(const Content &content, const QString &local) const
    {
        for (const Node *attribute : content.attributes) {
            if (attributeNameOf(attribute) == local)
                return attribute;
        }
        return nullptr;
    }
    Type attributeType(const Node *attribute) const
    {
        const Node *declaration = attribute;
        if (attribute->has("ref"))
            if (const Node *global = this->global('a', resolveQName(attribute, attribute->attr("ref"))))
                declaration = global;
        if (const Node *s = declaration->child("simpleType"))
            return {s, {}};
        if (declaration->has("type"))
            return resolveType(declaration, declaration->attr("type"));
        return {nullptr, QStringLiteral("string")};
    }

    // ---------------------------------------------------------------- places (completion, tooltips)

    // The declaration of element `element` (from the root down), or nullptr.
    const Node *declarationOfElement(int element, int depth = 0)
    {
        if (element < 0 || depth > 200)
            return nullptr;
        const int parent = m_nodes[size_t(element)].parent;
        if (parent < 0)
            return global('e', nameOf(element));
        const Node *parentDeclaration = declarationOfElement(parent, depth + 1);
        return parentDeclaration ? childDeclaration(contentOf(typeOf(parentDeclaration)), nameOf(element)) : nullptr;
    }
    const Node *declarationForNewChild(int parent, const QString &raw)
    {
        if (parent < 0) { // the root element: by its local name
            const qsizetype colon = raw.indexOf(QLatin1Char(':'));
            const QString local = colon < 0 ? raw : raw.mid(colon + 1);
            if (const Node *declaration = global('e', {QString(), local}))
                return declaration;
            return findGlobalByLocal(local);
        }
        const Node *parentDeclaration = declarationOfElement(parent);
        return parentDeclaration ? childDeclaration(contentOf(typeOf(parentDeclaration)), instanceName(parent, raw)) : nullptr;
    }
    const Node *findGlobalByLocal(const QString &local) const
    {
        for (auto it = m_bundle.globals.begin(); it != m_bundle.globals.end(); ++it) {
            if (it.key().startsWith(QLatin1String("e|")) && it.key().section(QLatin1Char('|'), 2) == local)
                return static_cast<const Node *>(it.value());
        }
        return nullptr;
    }
    Content contentOfDeclaration(const Node *declaration) { return contentOf(typeOf(declaration)); }
    std::vector<std::pair<const Node *, bool>> elementsAllowedIn(const Node *declaration)
    {
        std::vector<std::pair<const Node *, bool>> out;
        for (const Node *p : contentOf(typeOf(declaration)).particles)
            allElements(p, out, true, 0);
        return out;
    }
    std::vector<const Node *> globalElements() const
    {
        std::vector<const Node *> out;
        for (auto it = m_bundle.globals.begin(); it != m_bundle.globals.end(); ++it)
            if (it.key().startsWith(QLatin1String("e|")))
                out.push_back(static_cast<const Node *>(it.value()));
        return out;
    }
    QStringList enumerations(const Type &type, int depth = 0)
    {
        QStringList out;
        if (!type.node || depth > 16) {
            if (type.builtin == QLatin1String("boolean"))
                out << QStringLiteral("true") << QStringLiteral("false");
            return out;
        }
        if (const Node *r = type.node->child("restriction")) {
            for (const auto &facet : r->children)
                if (facet->local == QLatin1String("enumeration"))
                    out << facet->attr("value");
            if (out.isEmpty() && r->has("base"))
                out = enumerations(resolveType(r, r->attr("base")), depth + 1);
        }
        if (const Node *u = type.node->child("union")) {
            for (const auto &child : u->children)
                if (child->local == QLatin1String("simpleType"))
                    out << enumerations({child.get(), {}}, depth + 1);
        }
        return out;
    }

private:
    const Bundle &m_bundle;
    const std::vector<StructureNode> &m_nodes;
    QByteArrayView m_text;
    const StructureValues::Decode &m_decode;
    StructureChildren m_children;
    QHash<const Node *, Content> m_content;
    mutable QHash<const Node *, QSet<QString>> m_members;
    mutable QHash<const Node *, Accepts> m_accepts;
    mutable QHash<QString, bool> m_knownGlobal; // name key -> a global element of that name exists
    mutable QHash<int, QHash<QString, QString>> m_declarations;
    size_t m_steps = 0;
};

QString detailOf(const QString &type, const QString &documentation)
{
    const QString doc = shorten(documentation);
    return type.isEmpty() ? doc : doc.isEmpty() ? type : type + QStringLiteral(" – ") + doc;
}

} // namespace

Result validate(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, const StructureValues::Decode &decode)
{
    Result result;
    if (bundle.documents.empty())
        return result;
    Walker walker(bundle, tree, text, decode);
    const int root = walker.rootElement();
    if (root < 0)
        return result;
    const Node *declaration = walker.global('e', walker.nameOf(root));
    if (!declaration)
        walker.issue(root, Text::tr("The schema has no element <%1>.").arg(walker.rawName(root)));
    else
        walker.checkElement(root, declaration);
    result.issues = std::move(walker.issues);
    std::stable_sort(result.issues.begin(), result.issues.end(), [](const SyntaxError &a, const SyntaxError &b) { return a.offset < b.offset; });
    return result;
}

std::vector<Hint> elementHints(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, int parent,
                               const StructureValues::Decode &decode)
{
    Walker walker(bundle, tree, text, decode);
    std::vector<Hint> hints;
    QStringList seen;
    const auto add = [&](const Node *declaration, bool required) {
        const QString name = declaration->attr("name");
        if (name.isEmpty() || seen.contains(name))
            return;
        seen << name;
        hints.push_back({name, detailOf(walker.typeName(declaration), walker.documentationOf(declaration)), required});
    };
    if (parent < 0) {
        for (const Node *declaration : walker.globalElements())
            add(declaration, false);
    } else if (const Node *declaration = walker.declarationOfElement(parent)) {
        for (const auto &[child, required] : walker.elementsAllowedIn(declaration))
            add(child, required);
    }
    std::stable_sort(hints.begin(), hints.end(), [](const Hint &a, const Hint &b) { return a.required > b.required; });
    return hints;
}

std::vector<Hint> attributeHints(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, int parent,
                                 const QString &element, const StructureValues::Decode &decode)
{
    Walker walker(bundle, tree, text, decode);
    std::vector<Hint> hints;
    const Node *declaration = walker.declarationForNewChild(parent, element);
    if (!declaration)
        return hints;
    for (const Node *attribute : walker.contentOfDeclaration(declaration).attributes) {
        const QString name = walker.attributeNameOf(attribute);
        if (name.isEmpty() || attribute->attr("use") == QLatin1String("prohibited"))
            continue;
        const Type type = walker.attributeType(attribute);
        hints.push_back({name, detailOf(type.builtin.isEmpty() ? attribute->attr("type") : type.builtin, attribute->documentation),
                         attribute->attr("use") == QLatin1String("required")});
    }
    std::stable_sort(hints.begin(), hints.end(), [](const Hint &a, const Hint &b) { return a.required > b.required; });
    return hints;
}

std::vector<Hint> valueHints(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, int parent, const QString &element,
                             const QString &attribute, const StructureValues::Decode &decode)
{
    Walker walker(bundle, tree, text, decode);
    std::vector<Hint> hints;
    const Node *declaration = walker.declarationForNewChild(parent, element);
    if (!declaration)
        return hints;
    const Node *attributeDeclaration = walker.attributeDeclaration(walker.contentOfDeclaration(declaration), attribute);
    if (!attributeDeclaration)
        return hints;
    for (const QString &value : walker.enumerations(walker.attributeType(attributeDeclaration)))
        hints.push_back({value, QString(), false});
    return hints;
}

QString describe(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, int node, const StructureValues::Decode &decode)
{
    if (node < 0)
        return {};
    Walker walker(bundle, tree, text, decode);
    const StructureNode &s = tree.nodes[size_t(node)];
    QStringList lines;
    if (s.kind == Kind::Element) {
        const Node *declaration = walker.declarationOfElement(node);
        if (!declaration)
            return {};
        if (!walker.typeName(declaration).isEmpty())
            lines << Text::tr("Type: %1").arg(walker.typeName(declaration));
        if (const QString doc = walker.documentationOf(declaration); !doc.isEmpty())
            lines << QString() << doc;
    } else if (s.kind == Kind::Scalar && s.parent >= 0) {
        const Node *declaration = walker.declarationOfElement(s.parent);
        const Node *attribute = declaration ? walker.attributeDeclaration(walker.contentOfDeclaration(declaration), walker.rawName(node)) : nullptr;
        if (!attribute)
            return {};
        const Type type = walker.attributeType(attribute);
        QString typeName = type.builtin.isEmpty() ? attribute->attr("type") : type.builtin;
        if (typeName.isEmpty() && type.node && type.node->child("restriction")) // an inline type: its base
            typeName = type.node->child("restriction")->attr("base").section(QLatin1Char(':'), -1);
        lines << Text::tr("Type: %1").arg(typeName);
        if (attribute->attr("use") == QLatin1String("required"))
            lines << Text::tr("Required.");
        if (const QStringList values = walker.enumerations(type); !values.isEmpty())
            lines << Text::tr("Allowed: %1").arg(values.mid(0, 12).join(QStringLiteral(", ")));
        if (!attribute->documentation.isEmpty())
            lines << QString() << attribute->documentation;
    }
    return lines.join(QLatin1Char('\n')).trimmed();
}

} // namespace wplus::XmlSchema
