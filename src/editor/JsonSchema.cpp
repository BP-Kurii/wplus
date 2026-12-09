#include "editor/JsonSchema.h"
#include "editor/StructureChildren.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <set>

namespace wplus::JsonSchema {

namespace {

class Text
{
    Q_DECLARE_TR_FUNCTIONS(wplus::JsonSchema)
};

using Kind = StructureNode::Kind;
using Literal = ValuePath::Literal;
using Severity = SyntaxError::Severity;

constexpr int kMaxDepth = 64;             // nested schemas for one node ($ref chains, combinations)
constexpr size_t kMaxSteps = 2'000'000;   // schema checks per document: never hang on huge files
constexpr int kMaxExpanded = 64;          // schemas collected for one place (hints, tooltips)

// A schema and the document it belongs to (the base of its $refs).
struct Schema
{
    QJsonValue value;
    QString base;
};

QString uriWithoutFragment(const QUrl &url)
{
    QUrl copy = url;
    copy.setFragment(QString());
    return copy.toString();
}

QString compact(const QJsonValue &value)
{
    if (value.isString())
        return QStringLiteral("\"%1\"").arg(value.toString());
    if (value.isDouble()) {
        const double d = value.toDouble();
        return d == std::floor(d) && std::abs(d) < 1e15 ? QString::number(qint64(d)) : QString::number(d, 'g', 15);
    }
    if (value.isBool())
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (value.isNull())
        return QStringLiteral("null");
    return QString::fromUtf8(value.isObject() ? QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact)
                                              : QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact));
}

QString listOf(const QJsonArray &values)
{
    QStringList parts;
    for (const QJsonValue &v : values) {
        if (parts.size() == 8) {
            parts << QStringLiteral("…");
            break;
        }
        parts << compact(v);
    }
    return parts.join(QStringLiteral(", "));
}

// The first sentence of a description (for completion details).
QString firstSentence(const QString &text)
{
    const QString line = text.section(QLatin1Char('\n'), 0, 0).trimmed();
    const qsizetype dot = line.indexOf(QLatin1String(". "));
    return (dot > 0 ? line.left(dot + 1) : line).left(120);
}

class Walker
{
public:
    Walker(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, bool yaml, const StructureValues::Decode &decode)
        : m_bundle(bundle)
        , m_nodes(tree.nodes)
        , m_text(text)
        , m_yaml(yaml)
        , m_decode(decode)
        , m_children(tree.nodes)
    {
    }

    // The document's value: its first top-level node.
    int rootNode() const { return m_children.count(-1) > 0 ? *m_children.begin(-1) : -1; }
    Schema rootSchema() const
    {
        const QJsonValue *document = m_bundle.document(m_bundle.root);
        return {document ? *document : QJsonValue(true), m_bundle.root};
    }
    QStringList missing() const { return m_missing; }

    // ---------------------------------------------------------------- the document

    QString typeOf(int node) const
    {
        const StructureNode &s = m_nodes[size_t(node)];
        if (s.kind == Kind::Object || s.kind == Kind::Section)
            return QStringLiteral("object");
        if (s.kind == Kind::Array)
            return QStringLiteral("array");
        const Literal value = literal(node);
        switch (value.type) {
        case Literal::Type::String: return QStringLiteral("string");
        case Literal::Type::Number: return isInteger(value) ? QStringLiteral("integer") : QStringLiteral("number");
        case Literal::Type::Bool: return QStringLiteral("boolean");
        case Literal::Type::Null:
        case Literal::Type::None: return QStringLiteral("null");
        }
        return {};
    }
    static bool isInteger(const Literal &value)
    {
        return value.type == Literal::Type::Number && std::isfinite(value.number) && value.number == std::floor(value.number);
    }
    Literal literal(int node) const { return StructureValues::scalarValue(m_nodes[size_t(node)], m_text, m_yaml, m_decode); }
    QString keyOf(int node) const { return StructureValues::key(m_nodes[size_t(node)], m_text, m_decode); }
    bool isObject(int node) const
    {
        const Kind kind = m_nodes[size_t(node)].kind;
        return kind == Kind::Object || kind == Kind::Section;
    }
    bool isArray(int node) const { return m_nodes[size_t(node)].kind == Kind::Array; }
    std::vector<int> children(int node) const { return {m_children.begin(node), m_children.end(node)}; }

    // The node as a JSON value (for enum, const and uniqueItems).
    QJsonValue toJson(int node) const
    {
        if (isObject(node)) {
            QJsonObject object;
            for (const int child : children(node))
                object.insert(keyOf(child), toJson(child));
            return object;
        }
        if (isArray(node)) {
            QJsonArray array;
            for (const int child : children(node))
                array.append(toJson(child));
            return array;
        }
        const Literal value = literal(node);
        switch (value.type) {
        case Literal::Type::String: return value.text;
        case Literal::Type::Number: return value.number;
        case Literal::Type::Bool: return value.number != 0;
        default: return QJsonValue(QJsonValue::Null);
        }
    }

    // Where an issue about the node is marked: a value, else the key, else the first character.
    std::pair<qint64, qint64> markOf(int node, bool key = false) const
    {
        const StructureNode &s = m_nodes[size_t(node)];
        if (!key && s.kind == Kind::Scalar) {
            const auto [start, end] = StructureValues::valueRange(s, m_text);
            if (end > start)
                return {start, end - start};
        }
        if (s.nameStart >= 0)
            return {s.nameStart, s.nameLength};
        return {s.start, 1};
    }

    // ---------------------------------------------------------------- schemas

    // The schema a $ref points to.
    std::optional<Schema> follow(const Schema &schema, const QString &ref)
    {
        QString document;
        QString missing;
        const auto target = m_bundle.resolve(schema.base, ref, &document, &missing);
        if (!missing.isEmpty() && !m_missing.contains(missing))
            m_missing << missing;
        if (!target)
            return std::nullopt;
        return Schema{*target, document};
    }

    // The one alternative of anyOf/oneOf that object `node` names: an OpenAPI/FHIR
    // "discriminator" {propertyName, mapping}, or alternatives that each fix one property with a
    // "const" (FHIR's ResourceList: "resourceType"). nullopt: none named (or not decidable).
    std::optional<QJsonValue> discriminated(const Schema &schema, const QJsonObject &o, const QJsonArray &branches, int node)
    {
        if (node < 0 || !isObject(node) || branches.size() < 2)
            return std::nullopt;
        const auto member = [&](const QString &name) -> std::optional<QString> {
            for (const int child : children(node))
                if (keyOf(child) == name && m_nodes[size_t(child)].kind == Kind::Scalar)
                    return literal(child).text;
            return std::nullopt;
        };
        const QJsonObject discriminator = o.value(QLatin1String("discriminator")).toObject();
        if (const QString property = discriminator.value(QLatin1String("propertyName")).toString(); !property.isEmpty()) {
            const auto value = member(property);
            const QJsonValue ref = discriminator.value(QLatin1String("mapping")).toObject().value(value.value_or(QString()));
            if (value && ref.isString())
                return QJsonObject{{QStringLiteral("$ref"), ref}};
        }
        // Alternatives fixed by a const: worked out once per list of alternatives.
        const QString cacheKey = schema.base + QLatin1Char('|') + QString::number(branches.size()) + QLatin1Char('|')
                                 + branches.first().toObject().value(QLatin1String("$ref")).toString()
                                 + branches.last().toObject().value(QLatin1String("$ref")).toString();
        auto cached = m_discriminators.find(cacheKey);
        if (cached == m_discriminators.end()) {
            Discriminator d;
            for (qsizetype i = 0; i < branches.size() && d.ok; ++i) {
                Schema branch{branches[i], schema.base};
                const QJsonObject bo = branches[i].toObject();
                if (bo.contains(QLatin1String("$ref"))) {
                    const auto target = follow(branch, bo.value(QLatin1String("$ref")).toString());
                    if (!target) {
                        d.ok = false;
                        break;
                    }
                    branch = *target;
                }
                const QJsonObject properties = branch.value.toObject().value(QLatin1String("properties")).toObject();
                if (i == 0) {
                    for (auto it = properties.begin(); it != properties.end() && d.property.isEmpty(); ++it)
                        if (it.value().toObject().value(QLatin1String("const")).isString())
                            d.property = it.key();
                }
                const QJsonValue value = properties.value(d.property).toObject().value(QLatin1String("const"));
                if (d.property.isEmpty() || !value.isString() || d.index.contains(value.toString()))
                    d.ok = false;
                else
                    d.index.insert(value.toString(), int(i));
            }
            cached = m_discriminators.insert(cacheKey, d);
        }
        if (!cached->ok)
            return std::nullopt;
        const auto value = member(cached->property);
        if (!value || !cached->index.contains(*value))
            return std::nullopt;
        return branches[cached->index.value(*value)];
    }

    // `schema` with what it refers to and combines (for hints and tooltips; not for checks); with
    // `node`, only the alternative it names (discriminated above).
    void expand(const Schema &schema, std::vector<Schema> &out, int depth = 0, int node = -1)
    {
        if (depth > 16 || int(out.size()) >= kMaxExpanded || !schema.value.isObject())
            return;
        out.push_back(schema);
        const QJsonObject o = schema.value.toObject();
        if (o.contains(QLatin1String("$ref"))) {
            if (const auto target = follow(schema, o.value(QLatin1String("$ref")).toString()))
                expand(*target, out, depth + 1, node);
        }
        for (const char *keyword : {"allOf", "anyOf", "oneOf"}) {
            const QJsonArray branches = o.value(QLatin1String(keyword)).toArray();
            if (keyword != std::string_view("allOf")) {
                if (const auto chosen = discriminated(schema, o, branches, node)) {
                    expand({*chosen, schema.base}, out, depth + 1, node);
                    continue;
                }
            }
            for (const QJsonValue &sub : branches)
                expand({sub, schema.base}, out, depth + 1, node);
        }
        for (const char *keyword : {"then", "else"}) {
            if (o.contains(QLatin1String(keyword)))
                expand({o.value(QLatin1String(keyword)), schema.base}, out, depth + 1, node);
        }
    }

    // The schemas of member `key` (or item `index`) of objects/arrays checked with `parents`.
    std::vector<Schema> childSchemas(const std::vector<Schema> &parents, const QString &key, int index)
    {
        std::vector<Schema> out;
        for (const Schema &parent : parents) {
            const QJsonObject o = parent.value.toObject();
            if (index < 0) {
                bool matched = false;
                if (const QJsonValue p = o.value(QLatin1String("properties")).toObject().value(key); !p.isUndefined()) {
                    out.push_back({p, parent.base});
                    matched = true;
                }
                const QJsonObject patterns = o.value(QLatin1String("patternProperties")).toObject();
                for (auto it = patterns.begin(); it != patterns.end(); ++it) {
                    if (regex(it.key()).match(key).hasMatch()) {
                        out.push_back({it.value(), parent.base});
                        matched = true;
                    }
                }
                if (!matched && o.value(QLatin1String("additionalProperties")).isObject())
                    out.push_back({o.value(QLatin1String("additionalProperties")), parent.base});
            } else {
                const QJsonArray prefix = o.value(QLatin1String("prefixItems")).toArray();
                const QJsonValue items = o.value(QLatin1String("items"));
                if (index < prefix.size())
                    out.push_back({prefix.at(index), parent.base});
                else if (items.isArray() && index < items.toArray().size()) // draft-07 tuples
                    out.push_back({items.toArray().at(index), parent.base});
                else if (items.isArray() && o.value(QLatin1String("additionalItems")).isObject())
                    out.push_back({o.value(QLatin1String("additionalItems")), parent.base});
                else if (items.isObject())
                    out.push_back({items, parent.base});
            }
        }
        return out;
    }

    // The expanded schemas that describe `node` (-1: none), from the root down its parents.
    std::vector<Schema> schemasOf(int node)
    {
        std::vector<int> path;
        for (int n = node; n >= 0; n = m_nodes[size_t(n)].parent)
            path.push_back(n);
        std::reverse(path.begin(), path.end());
        if (path.empty() || path.front() != rootNode())
            return {};
        std::vector<Schema> current;
        expand(rootSchema(), current, 0, path.front());
        for (size_t i = 1; i < path.size() && !current.empty(); ++i) {
            const int child = path[i];
            const bool item = isArray(path[i - 1]);
            const std::vector<Schema> direct =
                childSchemas(current, item ? QString() : keyOf(child), item ? m_nodes[size_t(child)].index : -1);
            current.clear();
            for (const Schema &schema : direct)
                expand(schema, current, 0, child);
        }
        return current;
    }

    const QRegularExpression &regex(const QString &pattern)
    {
        auto it = m_regexes.find(pattern);
        if (it == m_regexes.end())
            it = m_regexes.insert(pattern, QRegularExpression(pattern));
        return it.value();
    }

    // ---------------------------------------------------------------- checks

    void issue(std::vector<SyntaxError> &out, int node, const QString &message, bool key = false,
               Severity severity = Severity::Warning) const
    {
        if (out.size() >= kMaxIssues)
            return;
        const auto [offset, length] = markOf(node, key);
        out.push_back({offset, length, message, severity});
    }

    void check(int node, const Schema &schema, std::vector<SyntaxError> &out, int depth = 0)
    {
        if (++m_steps > kMaxSteps || depth > kMaxDepth || out.size() >= kMaxIssues)
            return;
        if (schema.value.isBool()) {
            if (!schema.value.toBool())
                issue(out, node, Text::tr("No value is allowed here."));
            return;
        }
        if (!schema.value.isObject())
            return;
        const QJsonObject o = schema.value.toObject();
        if (o.contains(QLatin1String("$ref"))) {
            if (const auto target = follow(schema, o.value(QLatin1String("$ref")).toString()))
                check(node, *target, out, depth + 1);
        }
        const QString type = typeOf(node);
        if (const QJsonValue t = o.value(QLatin1String("type")); !t.isUndefined()) {
            QStringList allowed;
            for (const QJsonValue &v : t.isArray() ? t.toArray() : QJsonArray{t})
                allowed << v.toString();
            // An integer is a number too.
            const bool ok = allowed.contains(type) || (type == QLatin1String("integer") && allowed.contains(QLatin1String("number")));
            if (!ok) {
                ++m_typeErrors;
                issue(out, node, Text::tr("Expected %1, not %2.").arg(allowed.join(Text::tr(" or ")), type));
                return; // the other keywords would only repeat it
            }
        }
        if (o.contains(QLatin1String("enum"))) {
            const QJsonArray values = o.value(QLatin1String("enum")).toArray();
            const QJsonValue value = toJson(node);
            if (!values.contains(value))
                issue(out, node, Text::tr("Allowed values: %1.").arg(listOf(values)));
        }
        if (o.contains(QLatin1String("const")) && toJson(node) != o.value(QLatin1String("const")))
            issue(out, node, Text::tr("The value must be %1.").arg(compact(o.value(QLatin1String("const")))));
        if (o.value(QLatin1String("deprecated")).toBool() && m_nodes[size_t(node)].nameStart >= 0)
            issue(out, node, Text::tr("\"%1\" is deprecated.").arg(keyOf(node)), true, Severity::Hint);

        if (type == QLatin1String("number") || type == QLatin1String("integer"))
            checkNumber(node, o, out);
        else if (type == QLatin1String("string"))
            checkString(node, literal(node).text, o, out, false);
        else if (type == QLatin1String("object"))
            checkObject(node, schema, o, out, depth);
        else if (type == QLatin1String("array"))
            checkArray(node, schema, o, out, depth);

        for (const QJsonValue &sub : o.value(QLatin1String("allOf")).toArray())
            check(node, {sub, schema.base}, out, depth + 1);
        for (const char *keyword : {"anyOf", "oneOf"}) {
            const QJsonArray branches = o.value(QLatin1String(keyword)).toArray();
            if (branches.isEmpty())
                continue;
            // The alternative the value names (discriminator, a const such as FHIR's "resourceType"):
            // only that one is checked (fast, and its messages are the ones that matter).
            if (const auto chosen = discriminated(schema, o, branches, node)) {
                check(node, {*chosen, schema.base}, out, depth + 1);
                continue;
            }
            // The alternative that fits best: a wrong type counts more than other issues.
            std::vector<SyntaxError> best;
            size_t bestScore = 0;
            bool haveBest = false;
            int passing = 0;
            for (const QJsonValue &sub : branches) {
                std::vector<SyntaxError> trial;
                const size_t typeErrors = m_typeErrors;
                check(node, {sub, schema.base}, trial, depth + 1);
                const auto real = std::count_if(trial.begin(), trial.end(), [](const SyntaxError &e) { return e.severity != Severity::Hint; });
                const size_t score = trial.size() + 1000 * (m_typeErrors - typeErrors);
                if (real == 0) {
                    ++passing;
                } else if (!haveBest || score < bestScore) {
                    best = std::move(trial);
                    bestScore = score;
                    haveBest = true;
                }
            }
            if (passing == 0) // the alternative that fits best says what is wrong
                out.insert(out.end(), best.begin(), best.end());
            else if (passing > 1 && keyword == std::string_view("oneOf"))
                issue(out, node, Text::tr("The value fits more than one of the alternatives, but must fit exactly one."));
        }
        if (o.contains(QLatin1String("not"))) {
            std::vector<SyntaxError> trial;
            check(node, {o.value(QLatin1String("not")), schema.base}, trial, depth + 1);
            if (trial.empty())
                issue(out, node, Text::tr("This value is not allowed here."));
        }
        if (o.contains(QLatin1String("if"))) {
            std::vector<SyntaxError> trial;
            check(node, {o.value(QLatin1String("if")), schema.base}, trial, depth + 1);
            const char *branch = trial.empty() ? "then" : "else";
            if (o.contains(QLatin1String(branch)))
                check(node, {o.value(QLatin1String(branch)), schema.base}, out, depth + 1);
        }
    }

    void checkNumber(int node, const QJsonObject &o, std::vector<SyntaxError> &out) const
    {
        const double value = literal(node).number;
        const auto limit = [&](const char *keyword, bool below, bool exclusive) {
            const QJsonValue v = o.value(QLatin1String(keyword));
            if (!v.isDouble())
                return;
            const double bound = v.toDouble();
            bool exclusiveNow = exclusive;
            if (!exclusive) { // draft-04 style: exclusiveMinimum: true next to minimum
                const QJsonValue flag = o.value(QLatin1String(below ? "exclusiveMinimum" : "exclusiveMaximum"));
                exclusiveNow = flag.isBool() && flag.toBool();
            }
            const bool bad = below ? (exclusiveNow ? value <= bound : value < bound) : (exclusiveNow ? value >= bound : value > bound);
            if (!bad)
                return;
            const QString number = compact(v);
            issue(out, node,
                  below ? (exclusiveNow ? Text::tr("The value must be greater than %1.").arg(number) : Text::tr("The value must be at least %1.").arg(number))
                        : (exclusiveNow ? Text::tr("The value must be less than %1.").arg(number) : Text::tr("The value must be at most %1.").arg(number)));
        };
        limit("minimum", true, false);
        limit("maximum", false, false);
        limit("exclusiveMinimum", true, true);
        limit("exclusiveMaximum", false, true);
        if (const QJsonValue m = o.value(QLatin1String("multipleOf")); m.isDouble() && m.toDouble() > 0) {
            const double ratio = value / m.toDouble();
            if (std::abs(ratio - std::round(ratio)) > 1e-9)
                issue(out, node, Text::tr("The value must be a multiple of %1.").arg(compact(m)));
        }
    }

    void checkString(int node, const QString &text, const QJsonObject &o, std::vector<SyntaxError> &out, bool key)
    {
        const qsizetype length = text.toUcs4().size();
        if (const QJsonValue v = o.value(QLatin1String("minLength")); v.isDouble() && length < v.toInt())
            issue(out, node, Text::tr("The text must have at least %n character(s).", nullptr, v.toInt()), key);
        if (const QJsonValue v = o.value(QLatin1String("maxLength")); v.isDouble() && length > v.toInt())
            issue(out, node, Text::tr("The text may have at most %n character(s).", nullptr, v.toInt()), key);
        if (const QJsonValue v = o.value(QLatin1String("pattern")); v.isString()) {
            const QRegularExpression &re = regex(v.toString());
            if (re.isValid() && !re.match(text).hasMatch())
                issue(out, node, Text::tr("The text does not match the pattern %1.").arg(v.toString()), key);
        }
        if (key && o.contains(QLatin1String("enum")) && !o.value(QLatin1String("enum")).toArray().contains(QJsonValue(text)))
            issue(out, node, Text::tr("Allowed names: %1.").arg(listOf(o.value(QLatin1String("enum")).toArray())), true);
    }

    void checkObject(int node, const Schema &schema, const QJsonObject &o, std::vector<SyntaxError> &out, int depth)
    {
        const std::vector<int> members = children(node);
        QStringList keys;
        for (const int member : members)
            keys << keyOf(member);
        const QJsonObject properties = o.value(QLatin1String("properties")).toObject();
        const QJsonObject patterns = o.value(QLatin1String("patternProperties")).toObject();
        const QJsonValue additional = o.value(QLatin1String("additionalProperties"));
        const QJsonValue unevaluated = o.value(QLatin1String("unevaluatedProperties"));
        const QJsonValue names = o.value(QLatin1String("propertyNames"));
        for (size_t i = 0; i < members.size(); ++i) {
            const int member = members[i];
            const QString &key = keys[qsizetype(i)];
            bool matched = false;
            if (const QJsonValue p = properties.value(key); !p.isUndefined()) {
                check(member, {p, schema.base}, out, depth + 1);
                matched = true;
            }
            for (auto it = patterns.begin(); it != patterns.end(); ++it) {
                if (regex(it.key()).match(key).hasMatch()) {
                    check(member, {it.value(), schema.base}, out, depth + 1);
                    matched = true;
                }
            }
            if (!matched && !additional.isUndefined()) {
                if (additional.isBool() && !additional.toBool())
                    issue(out, member, Text::tr("The property \"%1\" is not allowed here.").arg(key), true);
                else
                    check(member, {additional, schema.base}, out, depth + 1);
            }
            if (names.isObject())
                checkString(member, key, names.toObject(), out, true);
        }
        // unevaluatedProperties (2019+): keys that no schema applied here describes, also those of
        // allOf, $ref ... (anyOf/oneOf/if: all branches count, a little generous).
        if (!unevaluated.isUndefined() && additional.isUndefined()) {
            QSet<QString> evaluated;
            collectEvaluated(schema, keys, evaluated, 0);
            for (size_t i = 0; i < members.size(); ++i) {
                const QString &key = keys[qsizetype(i)];
                if (evaluated.contains(key))
                    continue;
                if (unevaluated.isBool() && !unevaluated.toBool())
                    issue(out, members[i], Text::tr("The property \"%1\" is not allowed here.").arg(key), true);
                else
                    check(members[i], {unevaluated, schema.base}, out, depth + 1);
            }
        }
        for (const QJsonValue &required : o.value(QLatin1String("required")).toArray()) {
            if (required.isString() && !keys.contains(required.toString()))
                issue(out, node, Text::tr("The property \"%1\" is missing.").arg(required.toString()), true);
        }
        if (const QJsonValue v = o.value(QLatin1String("minProperties")); v.isDouble() && keys.size() < v.toInt())
            issue(out, node, Text::tr("At least %n property(ies) are needed.", nullptr, v.toInt()), true);
        if (const QJsonValue v = o.value(QLatin1String("maxProperties")); v.isDouble() && keys.size() > v.toInt())
            issue(out, node, Text::tr("At most %n property(ies) are allowed.", nullptr, v.toInt()), true);
        // dependentRequired, and draft-07 "dependencies" (lists of names, or schemas)
        for (const char *keyword : {"dependentRequired", "dependencies", "dependentSchemas"}) {
            const QJsonObject dependencies = o.value(QLatin1String(keyword)).toObject();
            for (auto it = dependencies.begin(); it != dependencies.end(); ++it) {
                const qsizetype at = keys.indexOf(it.key());
                if (at < 0)
                    continue;
                if (it.value().isArray()) {
                    for (const QJsonValue &needed : it.value().toArray()) {
                        if (!keys.contains(needed.toString()))
                            issue(out, members[size_t(at)], Text::tr("\"%1\" needs \"%2\" too.").arg(it.key(), needed.toString()), true);
                    }
                } else {
                    check(node, {it.value(), schema.base}, out, depth + 1);
                }
            }
        }
    }

    // The keys of `keys` that `schema` or the schemas it applies describe.
    void collectEvaluated(const Schema &schema, const QStringList &keys, QSet<QString> &evaluated, int depth)
    {
        if (depth > 16 || !schema.value.isObject())
            return;
        const QJsonObject o = schema.value.toObject();
        const QJsonObject properties = o.value(QLatin1String("properties")).toObject();
        const QJsonObject patterns = o.value(QLatin1String("patternProperties")).toObject();
        const QJsonValue additional = o.value(QLatin1String("additionalProperties"));
        for (const QString &key : keys) {
            if (properties.contains(key) || (!additional.isUndefined() && !(additional.isBool() && !additional.toBool()))) {
                evaluated.insert(key);
                continue;
            }
            for (auto it = patterns.begin(); it != patterns.end(); ++it) {
                if (regex(it.key()).match(key).hasMatch()) {
                    evaluated.insert(key);
                    break;
                }
            }
        }
        if (o.contains(QLatin1String("$ref"))) {
            if (const auto target = follow(schema, o.value(QLatin1String("$ref")).toString()))
                collectEvaluated(*target, keys, evaluated, depth + 1);
        }
        for (const char *keyword : {"allOf", "anyOf", "oneOf"}) {
            for (const QJsonValue &sub : o.value(QLatin1String(keyword)).toArray())
                collectEvaluated({sub, schema.base}, keys, evaluated, depth + 1);
        }
        for (const char *keyword : {"then", "else"}) {
            if (o.contains(QLatin1String(keyword)))
                collectEvaluated({o.value(QLatin1String(keyword)), schema.base}, keys, evaluated, depth + 1);
        }
        const QJsonObject dependent = o.value(QLatin1String("dependentSchemas")).toObject();
        for (auto it = dependent.begin(); it != dependent.end(); ++it)
            collectEvaluated({it.value(), schema.base}, keys, evaluated, depth + 1);
    }

    void checkArray(int node, const Schema &schema, const QJsonObject &o, std::vector<SyntaxError> &out, int depth)
    {
        const std::vector<int> items = children(node);
        const QJsonArray prefix = o.value(QLatin1String("prefixItems")).toArray();
        const QJsonValue itemSchema = o.value(QLatin1String("items"));
        for (size_t i = 0; i < items.size(); ++i) {
            QJsonValue sub;
            if (qsizetype(i) < prefix.size())
                sub = prefix.at(qsizetype(i));
            else if (itemSchema.isArray()) // draft-07 tuples
                sub = qsizetype(i) < itemSchema.toArray().size() ? itemSchema.toArray().at(qsizetype(i)) : o.value(QLatin1String("additionalItems"));
            else
                sub = itemSchema;
            if (!sub.isUndefined())
                check(items[i], {sub, schema.base}, out, depth + 1);
        }
        if (const QJsonValue v = o.value(QLatin1String("minItems")); v.isDouble() && qsizetype(items.size()) < v.toInt())
            issue(out, node, Text::tr("At least %n item(s) are needed.", nullptr, v.toInt()), true);
        if (const QJsonValue v = o.value(QLatin1String("maxItems")); v.isDouble() && qsizetype(items.size()) > v.toInt())
            issue(out, node, Text::tr("At most %n item(s) are allowed.", nullptr, v.toInt()), true);
        if (o.value(QLatin1String("uniqueItems")).toBool() && items.size() <= 10000) {
            QJsonArray seen;
            for (const int item : items) {
                const QJsonValue value = toJson(item);
                if (seen.contains(value)) {
                    issue(out, item, Text::tr("This item is there twice; the items must be unique."));
                    break;
                }
                seen.append(value);
            }
        }
        if (o.contains(QLatin1String("contains"))) {
            const Schema contains{o.value(QLatin1String("contains")), schema.base};
            const bool found = std::any_of(items.begin(), items.end(), [&](int item) {
                std::vector<SyntaxError> trial;
                check(item, contains, trial, depth + 1);
                return trial.empty();
            });
            if (!found)
                issue(out, node, Text::tr("No item has the required form."), true);
        }
    }

private:
    const Bundle &m_bundle;
    const std::vector<StructureNode> &m_nodes;
    QByteArrayView m_text;
    bool m_yaml;
    const StructureValues::Decode &m_decode;
    StructureChildren m_children;
    struct Discriminator
    {
        bool ok = true;
        QString property;
        QHash<QString, int> index; // const value -> alternative
    };
    QHash<QString, Discriminator> m_discriminators;
    QHash<QString, QRegularExpression> m_regexes;
    QStringList m_missing;
    size_t m_steps = 0;
    size_t m_typeErrors = 0; // wrong types seen so far (to rank alternatives)
};

QString typeText(const QJsonObject &o)
{
    const QJsonValue t = o.value(QLatin1String("type"));
    QStringList types;
    for (const QJsonValue &v : t.isArray() ? t.toArray() : QJsonArray{t})
        if (v.isString())
            types << v.toString();
    return types.join(QStringLiteral(" | "));
}

} // namespace

// ---------------------------------------------------------------- Bundle

void Bundle::add(const QString &uri, const QJsonValue &schema)
{
    auto stored = std::make_shared<const QJsonValue>(schema);
    const QString key = uriWithoutFragment(QUrl(uri));
    m_documents.insert(key, stored);
    if (const QString id = schema.toObject().value(QLatin1String("$id")).toString(); !id.isEmpty())
        m_documents.insert(uriWithoutFragment(QUrl(key).resolved(QUrl(id))), stored);
    if (const QString id = schema.toObject().value(QLatin1String("id")).toString(); !id.isEmpty()) // draft-04
        m_documents.insert(uriWithoutFragment(QUrl(key).resolved(QUrl(id))), stored);
}

bool Bundle::contains(const QString &uri) const
{
    return m_documents.contains(uriWithoutFragment(QUrl(uri)));
}

const QJsonValue *Bundle::document(const QString &uri) const
{
    const auto it = m_documents.find(uriWithoutFragment(QUrl(uri)));
    return it == m_documents.end() ? nullptr : it.value().get();
}

std::optional<QJsonValue> Bundle::resolve(const QString &base, const QString &ref, QString *documentUri, QString *missing) const
{
    const QUrl target = QUrl(base).resolved(QUrl(ref));
    const QString uri = uriWithoutFragment(target);
    const QJsonValue *document = this->document(uri);
    if (!document) {
        if (missing)
            *missing = uri;
        return std::nullopt;
    }
    if (documentUri)
        *documentUri = uri;
    const QString fragment = target.fragment(QUrl::FullyDecoded);
    QJsonValue current = *document;
    if (fragment.isEmpty())
        return current;
    if (!fragment.startsWith(QLatin1Char('/')))
        return std::nullopt; // $anchor names are not supported
    for (QString part : fragment.mid(1).split(QLatin1Char('/'))) {
        part.replace(QLatin1String("~1"), QLatin1String("/")).replace(QLatin1String("~0"), QLatin1String("~"));
        if (current.isObject()) {
            current = current.toObject().value(part);
        } else if (current.isArray()) {
            bool ok = false;
            const int index = part.toInt(&ok);
            current = ok ? current.toArray().at(index) : QJsonValue(QJsonValue::Undefined);
        } else {
            return std::nullopt;
        }
        if (current.isUndefined())
            return std::nullopt;
    }
    return current;
}

// ---------------------------------------------------------------- the functions

Result validate(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, bool yaml, const StructureValues::Decode &decode)
{
    Result result;
    Walker walker(bundle, tree, text, yaml, decode);
    const int root = walker.rootNode();
    if (root < 0)
        return result;
    walker.check(root, walker.rootSchema(), result.issues);
    std::stable_sort(result.issues.begin(), result.issues.end(), [](const SyntaxError &a, const SyntaxError &b) { return a.offset < b.offset; });
    // The same message at the same place (from several schemas) once.
    result.issues.erase(std::unique(result.issues.begin(), result.issues.end(),
                                    [](const SyntaxError &a, const SyntaxError &b) {
                                        return a.offset == b.offset && a.length == b.length && a.message == b.message;
                                    }),
                        result.issues.end());
    result.missing = walker.missing();
    return result;
}

std::vector<KeyHint> keyHints(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, int container,
                              const StructureValues::Decode &decode)
{
    Walker walker(bundle, tree, text, false, decode);
    const int node = container < 0 ? walker.rootNode() : container;
    std::vector<Schema> schemas;
    QStringList present;
    if (node < 0) {
        walker.expand(walker.rootSchema(), schemas);
    } else if (walker.isArray(node)) { // a new item of the list
        for (const Schema &item : walker.childSchemas(walker.schemasOf(node), QString(), int(walker.children(node).size())))
            walker.expand(item, schemas);
    } else {
        schemas = walker.schemasOf(node);
        for (const int child : walker.children(node))
            present << walker.keyOf(child);
    }
    QStringList required;
    for (const Schema &schema : schemas) {
        for (const QJsonValue &name : schema.value.toObject().value(QLatin1String("required")).toArray())
            required << name.toString();
    }
    std::vector<KeyHint> hints;
    QStringList seen;
    for (const Schema &schema : schemas) {
        const QJsonObject properties = schema.value.toObject().value(QLatin1String("properties")).toObject();
        for (auto it = properties.begin(); it != properties.end(); ++it) {
            if (present.contains(it.key()) || seen.contains(it.key()))
                continue;
            seen << it.key();
            std::vector<Schema> own;
            walker.expand({it.value(), schema.base}, own);
            QString type;
            QString description;
            bool deprecated = false;
            for (const Schema &s : own) {
                const QJsonObject o = s.value.toObject();
                if (type.isEmpty())
                    type = typeText(o);
                if (description.isEmpty())
                    description = firstSentence(o.value(QLatin1String("description")).toString());
                deprecated = deprecated || o.value(QLatin1String("deprecated")).toBool();
            }
            const QString detail = type.isEmpty() ? description : description.isEmpty() ? type : type + QStringLiteral(" – ") + description;
            hints.push_back({it.key(), detail, required.contains(it.key()), deprecated});
        }
    }
    // Required keys first, in the order of "required" (the schema's author's order: the keys of a
    // JSON object come sorted by name); then the others, deprecated ones last.
    std::stable_sort(hints.begin(), hints.end(), [&required](const KeyHint &a, const KeyHint &b) {
        if (a.required != b.required)
            return a.required;
        if (a.required)
            return required.indexOf(a.name) < required.indexOf(b.name);
        return a.deprecated < b.deprecated;
    });
    return hints;
}

std::vector<ValueHint> valueHints(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, int container,
                                  const QString &key, const StructureValues::Decode &decode)
{
    Walker walker(bundle, tree, text, false, decode);
    const int node = container < 0 ? walker.rootNode() : container;
    std::vector<Schema> parents;
    if (node < 0)
        walker.expand(walker.rootSchema(), parents);
    else
        parents = walker.schemasOf(node);
    std::vector<Schema> schemas;
    for (const Schema &schema : walker.childSchemas(parents, key, -1))
        walker.expand(schema, schemas);
    std::vector<ValueHint> hints;
    QList<QJsonValue> seen;
    const auto add = [&](const QJsonValue &value, const QString &detail) {
        if (value.isObject() || value.isArray() || value.isUndefined() || seen.contains(value))
            return;
        seen << value;
        Literal literal;
        if (value.isString())
            literal = {Literal::Type::String, value.toString(), 0};
        else if (value.isDouble())
            literal = {Literal::Type::Number, compact(value), value.toDouble()};
        else if (value.isBool())
            literal = {Literal::Type::Bool, compact(value), value.toBool() ? 1.0 : 0.0};
        else
            literal = {Literal::Type::Null, {}, 0};
        hints.push_back({literal, detail});
    };
    for (const Schema &schema : schemas) {
        const QJsonObject o = schema.value.toObject();
        for (const QJsonValue &v : o.value(QLatin1String("enum")).toArray())
            add(v, firstSentence(o.value(QLatin1String("description")).toString()));
        add(o.value(QLatin1String("const")), QString());
        add(o.value(QLatin1String("default")), Text::tr("default"));
        for (const QJsonValue &v : o.value(QLatin1String("examples")).toArray())
            add(v, Text::tr("example"));
        const QString type = typeText(o);
        if (type.split(QStringLiteral(" | ")).contains(QLatin1String("boolean"))) {
            add(true, QString());
            add(false, QString());
        }
    }
    return hints;
}

QString describe(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, int node, const StructureValues::Decode &decode)
{
    if (node < 0)
        return {};
    Walker walker(bundle, tree, text, false, decode);
    QString title;
    QString description;
    QString type;
    QJsonArray allowed;
    QJsonValue byDefault(QJsonValue::Undefined);
    bool deprecated = false;
    for (const Schema &schema : walker.schemasOf(node)) {
        const QJsonObject o = schema.value.toObject();
        if (title.isEmpty())
            title = o.value(QLatin1String("title")).toString();
        if (description.isEmpty())
            description = o.value(QLatin1String("markdownDescription")).toString().isEmpty()
                              ? o.value(QLatin1String("description")).toString()
                              : o.value(QLatin1String("markdownDescription")).toString();
        if (type.isEmpty())
            type = typeText(o);
        if (allowed.isEmpty())
            allowed = o.value(QLatin1String("enum")).toArray();
        if (byDefault.isUndefined() && o.contains(QLatin1String("default")))
            byDefault = o.value(QLatin1String("default"));
        deprecated = deprecated || o.value(QLatin1String("deprecated")).toBool();
    }
    QStringList lines;
    if (!title.isEmpty())
        lines << title;
    if (!type.isEmpty())
        lines << Text::tr("Type: %1").arg(type);
    if (!allowed.isEmpty())
        lines << Text::tr("Allowed: %1").arg(listOf(allowed));
    if (!byDefault.isUndefined())
        lines << Text::tr("Default: %1").arg(compact(byDefault));
    if (deprecated)
        lines << Text::tr("Deprecated.");
    if (!description.isEmpty())
        lines << QString() << description.trimmed();
    return lines.join(QLatin1Char('\n')).trimmed();
}

} // namespace wplus::JsonSchema
