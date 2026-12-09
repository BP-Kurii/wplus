#include "core/ValuePath.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QXmlStreamReader>

#include <functional>
#include <memory>
#include <vector>

namespace wplus {

namespace {

class PathText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::ValuePath)
};

using ValuePath::Condition;
using ValuePath::Literal;
using ValuePath::Predicate;
using ValuePath::Query;
using ValuePath::Step;

// ---------------------------------------------------------------- parsing helpers

// The index of the bracket that closes the one at `open` ('[' or '('), skipping quoted text
// and nested brackets; -1 if there is none.
qsizetype closingBracket(const QString &text, qsizetype open)
{
    QChar quote;
    int depth = 0;
    for (qsizetype i = open; i < text.size(); ++i) {
        const QChar c = text[i];
        if (!quote.isNull()) {
            if (c == QLatin1Char('\\'))
                ++i;
            else if (c == quote)
                quote = QChar();
        } else if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            quote = c;
        } else if (c == QLatin1Char('[') || c == QLatin1Char('(')) {
            ++depth;
        } else if (c == QLatin1Char(']') || c == QLatin1Char(')')) {
            if (--depth == 0)
                return i;
        }
    }
    return -1;
}

// Splits at `separator` outside quotes and brackets.
QStringList splitOutside(const QString &text, const QString &separator)
{
    QStringList parts;
    QChar quote;
    int depth = 0;
    qsizetype start = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (!quote.isNull()) {
            if (c == QLatin1Char('\\'))
                ++i;
            else if (c == quote)
                quote = QChar();
        } else if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            quote = c;
        } else if (c == QLatin1Char('[') || c == QLatin1Char('(')) {
            ++depth;
        } else if (c == QLatin1Char(']') || c == QLatin1Char(')')) {
            --depth;
        } else if (depth == 0 && QStringView(text).mid(i).startsWith(separator)) {
            parts << text.mid(start, i - start);
            i += separator.size() - 1;
            start = i + 1;
        }
    }
    parts << text.mid(start);
    return parts;
}

bool isQuoted(const QString &text)
{
    return text.size() >= 2 && (text.front() == QLatin1Char('\'') || text.front() == QLatin1Char('"')) && text.back() == text.front();
}

QString unquote(const QString &text)
{
    QString inner = text.mid(1, text.size() - 2);
    inner.replace(QStringLiteral("\\") + text.front(), QString(text.front()));
    return inner;
}

// 'text', "text", a number, true, false, null.
std::optional<Literal> parseLiteral(const QString &raw)
{
    const QString text = raw.trimmed();
    Literal literal;
    if (isQuoted(text)) {
        literal.type = Literal::Type::String;
        literal.text = unquote(text);
        return literal;
    }
    if (text == QLatin1String("true") || text == QLatin1String("false")) {
        literal.type = Literal::Type::Bool;
        literal.number = text == QLatin1String("true") ? 1 : 0;
        literal.text = text;
        return literal;
    }
    if (text == QLatin1String("null")) {
        literal.type = Literal::Type::Null;
        return literal;
    }
    bool ok = false;
    const double number = text.toDouble(&ok);
    if (!ok || text.isEmpty())
        return std::nullopt;
    literal.type = Literal::Type::Number;
    literal.number = number;
    literal.text = text;
    return literal;
}

// The operator in a condition: its position, length and kind; -1 if there is none.
struct Operator
{
    qsizetype at = -1;
    int length = 0;
    Condition::Op op = Condition::Op::Exists;
};

Operator findOperator(const QString &text, bool xpath)
{
    QChar quote;
    int depth = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (!quote.isNull()) {
            if (c == QLatin1Char('\\'))
                ++i;
            else if (c == quote)
                quote = QChar();
            continue;
        }
        if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            quote = c;
            continue;
        }
        if (c == QLatin1Char('[') || c == QLatin1Char('('))
            ++depth;
        else if (c == QLatin1Char(']') || c == QLatin1Char(')'))
            --depth;
        if (depth > 0)
            continue;
        const QChar next = i + 1 < text.size() ? text[i + 1] : QChar();
        if (c == QLatin1Char('!') && next == QLatin1Char('='))
            return {i, 2, Condition::Op::NotEqual};
        if (c == QLatin1Char('<'))
            return next == QLatin1Char('=') ? Operator{i, 2, Condition::Op::LessEqual} : Operator{i, 1, Condition::Op::Less};
        if (c == QLatin1Char('>'))
            return next == QLatin1Char('=') ? Operator{i, 2, Condition::Op::GreaterEqual} : Operator{i, 1, Condition::Op::Greater};
        if (c == QLatin1Char('=')) {
            if (next == QLatin1Char('='))
                return {i, 2, Condition::Op::Equal};
            if (xpath)
                return {i, 1, Condition::Op::Equal};
        }
    }
    return {};
}

QString localName(const QString &name)
{
    const qsizetype colon = name.lastIndexOf(QLatin1Char(':'));
    return colon >= 0 ? name.mid(colon + 1) : name;
}

// ---------------------------------------------------------------- JSONPath

// "@", "@.a.b", "@['a b'].c" -> the names after @.
std::optional<QStringList> parseRelativeJsonPath(const QString &text)
{
    if (!text.startsWith(QLatin1Char('@')))
        return std::nullopt;
    QStringList names;
    qsizetype i = 1;
    while (i < text.size()) {
        if (text[i] == QLatin1Char('.')) {
            const qsizetype start = ++i;
            while (i < text.size() && text[i] != QLatin1Char('.') && text[i] != QLatin1Char('['))
                ++i;
            if (i == start)
                return std::nullopt;
            names << text.mid(start, i - start);
        } else if (text[i] == QLatin1Char('[')) {
            const qsizetype close = closingBracket(text, i);
            const QString inner = close < 0 ? QString() : text.mid(i + 1, close - i - 1).trimmed();
            if (!isQuoted(inner))
                return std::nullopt;
            names << unquote(inner);
            i = close + 1;
        } else {
            return std::nullopt;
        }
    }
    return names;
}

std::optional<std::vector<Condition>> parseJsonFilter(const QString &expression)
{
    std::vector<Condition> conditions;
    for (const QString &part : splitOutside(expression, QStringLiteral("&&"))) {
        const QString text = part.trimmed();
        Condition condition;
        const Operator op = findOperator(text, false);
        const QString left = (op.at < 0 ? text : text.left(op.at)).trimmed();
        const auto path = parseRelativeJsonPath(left);
        if (!path)
            return std::nullopt;
        condition.path = *path;
        if (op.at >= 0) {
            const auto value = parseLiteral(text.mid(op.at + op.length));
            if (!value)
                return std::nullopt;
            condition.op = op.op;
            condition.value = *value;
        }
        conditions.push_back(condition);
    }
    return conditions;
}

// ---------------------------------------------------------------- XPath

// "@a", "b", "b/c", "b/@a", "text()", "b/text()", "." -> a condition's path.
bool parseXPathOperand(const QString &text, Condition &condition)
{
    if (text == QLatin1String("."))
        return true;
    const QStringList parts = text.split(QLatin1Char('/'));
    for (qsizetype i = 0; i < parts.size(); ++i) {
        const QString part = parts[i].trimmed();
        const bool last = i == parts.size() - 1;
        if (part.isEmpty())
            return false;
        if (last && part == QLatin1String("text()")) {
            condition.text = true;
        } else if (last && part.startsWith(QLatin1Char('@')) && part.size() > 1) {
            condition.attribute = true;
            condition.path << localName(part.mid(1));
        } else if (part != QLatin1String(".")) {
            if (!part.front().isLetter() && part.front() != QLatin1Char('_'))
                return false;
            condition.path << localName(part);
        }
    }
    return true;
}

std::optional<Predicate> parseXPathPredicate(const QString &inner)
{
    Predicate predicate;
    bool isNumber = false;
    const int position = inner.toInt(&isNumber);
    if (isNumber) {
        predicate.kind = Predicate::Kind::Position;
        predicate.position = position;
        return predicate;
    }
    if (inner == QLatin1String("last()")) {
        predicate.kind = Predicate::Kind::Last;
        return predicate;
    }
    for (const QString &part : splitOutside(inner, QStringLiteral(" and "))) {
        const QString text = part.trimmed();
        Condition condition;
        const Operator op = findOperator(text, true);
        if (!parseXPathOperand((op.at < 0 ? text : text.left(op.at)).trimmed(), condition))
            return std::nullopt;
        if (op.at >= 0) {
            const auto value = parseLiteral(text.mid(op.at + op.length));
            if (!value)
                return std::nullopt;
            condition.op = op.op;
            condition.value = *value;
        }
        predicate.conditions.push_back(condition);
    }
    return predicate;
}

// ---------------------------------------------------------------- JSON values as a tree

struct JsonNode
{
    QJsonValue value;
    QString key;
    bool member = false;
};

struct JsonModel
{
    using Node = JsonNode;
    using Name = QString;
    static constexpr bool kOrdered = false;

    QJsonValue document;

    Node root() const { return {document, {}, false}; }
    Name name(const QString &text) const { return text; }
    template <class F>
    void forEachChild(const Node &node, F &&f) const
    {
        if (node.value.isObject()) {
            const QJsonObject object = node.value.toObject();
            for (auto it = object.begin(); it != object.end(); ++it)
                f(Node{it.value(), it.key(), true});
        } else if (node.value.isArray()) {
            for (const QJsonValue &item : node.value.toArray())
                f(Node{item, {}, false});
        }
    }
    template <class F>
    void forEachDescendant(const Node &node, F &&f) const
    {
        forEachChild(node, [&](const Node &child) {
            f(child);
            forEachDescendant(child, f);
        });
    }
    bool nameIs(const Node &node, const Name &name) const { return node.member && node.key == name; }
    bool isArray(const Node &node) const { return node.value.isArray(); }
    bool isElement(const Node &) const { return true; }
    std::optional<Node> attribute(const Node &, const Name &) const { return std::nullopt; }
    std::optional<Node> text(const Node &) const { return std::nullopt; }
    Literal value(const Node &node) const
    {
        Literal literal;
        const QJsonValue &v = node.value;
        if (v.isString()) {
            literal.type = Literal::Type::String;
            literal.text = v.toString();
        } else if (v.isDouble()) {
            literal.type = Literal::Type::Number;
            literal.number = v.toDouble();
            literal.text = QString::number(literal.number, 'g', 17);
        } else if (v.isBool()) {
            literal.type = Literal::Type::Bool;
            literal.number = v.toBool() ? 1 : 0;
        } else if (v.isNull()) {
            literal.type = Literal::Type::Null;
        }
        return literal;
    }
};

// ---------------------------------------------------------------- XML documents as a tree

struct XmlNode
{
    QString name; // local name
    std::vector<std::pair<QString, QString>> attributes;
    QString text; // all text inside, also of children
    std::vector<std::unique_ptr<XmlNode>> children;
    XmlNode *parent = nullptr;
    int order = 0;
};

std::unique_ptr<XmlNode> parseXml(const QByteArray &xml, QString *error)
{
    auto document = std::make_unique<XmlNode>(); // above the root element
    XmlNode *current = document.get();
    int order = 0;
    QXmlStreamReader reader(xml);
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            auto node = std::make_unique<XmlNode>();
            node->name = reader.name().toString();
            node->order = ++order;
            for (const QXmlStreamAttribute &a : reader.attributes())
                node->attributes.emplace_back(a.name().toString(), a.value().toString());
            node->parent = current;
            XmlNode *raw = node.get();
            current->children.push_back(std::move(node));
            current = raw;
        } else if (reader.isEndElement()) {
            current = current->parent ? current->parent : current;
        } else if (reader.isCharacters()) {
            for (XmlNode *n = current; n; n = n->parent)
                n->text += reader.text();
        }
    }
    if (reader.hasError()) {
        if (error)
            *error = PathText::tr("The answer is no valid XML: %1").arg(reader.errorString());
        return nullptr;
    }
    return document;
}

struct XmlRef
{
    const XmlNode *node = nullptr;
    int attribute = -1;
    bool text = false;
};

struct XmlModel
{
    using Node = XmlRef;
    using Name = QString;
    static constexpr bool kOrdered = true;

    const XmlNode *document = nullptr;

    Node root() const { return {document}; }
    Name name(const QString &text) const { return localName(text); }
    template <class F>
    void forEachChild(const Node &node, F &&f) const
    {
        if (node.attribute >= 0 || node.text)
            return;
        for (const auto &child : node.node->children)
            f(Node{child.get()});
    }
    template <class F>
    void forEachDescendant(const Node &node, F &&f) const
    {
        forEachChild(node, [&](const Node &child) {
            f(child);
            forEachDescendant(child, f);
        });
    }
    bool nameIs(const Node &node, const Name &name) const { return isElement(node) && node.node->name == name; }
    bool isArray(const Node &) const { return false; }
    bool isElement(const Node &node) const { return node.attribute < 0 && !node.text && node.node != document; }
    std::optional<Node> attribute(const Node &node, const Name &name) const
    {
        if (!isElement(node))
            return std::nullopt;
        for (size_t i = 0; i < node.node->attributes.size(); ++i) {
            if (node.node->attributes[i].first == name)
                return Node{node.node, int(i)};
        }
        return std::nullopt;
    }
    std::optional<Node> text(const Node &node) const
    {
        return isElement(node) ? std::optional<Node>(Node{node.node, -1, true}) : std::nullopt;
    }
    QString string(const Node &node) const
    {
        return node.attribute >= 0 ? node.node->attributes[size_t(node.attribute)].second : node.node->text;
    }
    Literal value(const Node &node) const { return {Literal::Type::String, string(node), 0}; }
    qint64 order(const Node &node) const
    {
        return qint64(node.node->order) * 65536 + (node.text ? 65535 : node.attribute + 1);
    }
};

} // namespace

// ---------------------------------------------------------------- ValuePath

namespace ValuePath {

std::optional<Query> parseJsonPath(const QString &path, QString *error)
{
    const auto fail = [error, &path](qsizetype at) -> std::optional<Query> {
        if (error)
            *error = PathText::tr("The JSONPath \"%1\" is not valid at position %2.").arg(path).arg(at + 1);
        return std::nullopt;
    };
    const QString p = path.trimmed();
    if (!p.startsWith(QLatin1Char('$')))
        return fail(0);
    Query query;
    query.language = Query::Language::JsonPath;
    qsizetype i = 1;
    while (i < p.size()) {
        Step step;
        if (p[i] == QLatin1Char('.')) {
            ++i;
            if (i < p.size() && p[i] == QLatin1Char('.')) {
                step.descendants = true;
                ++i;
            }
            if (i < p.size() && p[i] == QLatin1Char('[')) {
                if (!step.descendants)
                    return fail(i);
                // "..[0]": the bracket below, with the descendant flag
            } else {
                const qsizetype start = i;
                while (i < p.size() && p[i] != QLatin1Char('.') && p[i] != QLatin1Char('['))
                    ++i;
                const QString name = p.mid(start, i - start);
                if (name.isEmpty())
                    return fail(start);
                step.kind = name == QLatin1String("*") ? Step::Kind::All : Step::Kind::Name;
                step.name = name;
                query.steps.push_back(step);
                continue;
            }
        }
        if (i >= p.size() || p[i] != QLatin1Char('['))
            return fail(i);
        const qsizetype close = closingBracket(p, i);
        if (close < 0)
            return fail(i);
        const QString inner = p.mid(i + 1, close - i - 1).trimmed();
        if (inner == QLatin1String("*")) {
            step.kind = Step::Kind::All;
        } else if (isQuoted(inner)) {
            step.kind = Step::Kind::Name;
            step.name = unquote(inner);
        } else if (inner.startsWith(QLatin1Char('?'))) {
            const QString filter = inner.mid(1).trimmed();
            if (!filter.startsWith(QLatin1Char('(')) || closingBracket(filter, 0) != filter.size() - 1) {
                if (error)
                    *error = PathText::tr("The condition \"%1\" is not valid.").arg(inner);
                return std::nullopt;
            }
            const auto conditions = parseJsonFilter(filter.mid(1, filter.size() - 2));
            if (!conditions) {
                if (error)
                    *error = PathText::tr("The condition \"%1\" is not valid.").arg(inner);
                return std::nullopt;
            }
            step.kind = Step::Kind::Filter;
            step.conditions = *conditions;
        } else {
            bool ok = false;
            step.index = inner.toInt(&ok);
            if (!ok)
                return fail(i + 1);
            step.kind = Step::Kind::Index;
        }
        query.steps.push_back(step);
        i = close + 1;
    }
    return query;
}

std::optional<Query> parseXPath(const QString &path, QString *error)
{
    const QString p = path.trimmed();
    if (!p.startsWith(QLatin1Char('/'))) {
        if (error)
            *error = PathText::tr("The XPath \"%1\" must start with / or //.").arg(path);
        return std::nullopt;
    }
    const auto fail = [error, &path](qsizetype at) -> std::optional<Query> {
        if (error)
            *error = PathText::tr("The XPath \"%1\" is not valid at position %2.").arg(path).arg(at + 1);
        return std::nullopt;
    };
    Query query;
    query.language = Query::Language::XPath;
    qsizetype i = 0;
    while (i < p.size()) {
        Step step;
        if (QStringView(p).mid(i, 2) == QLatin1String("//")) {
            step.descendants = true;
            i += 2;
        } else if (p[i] == QLatin1Char('/')) {
            ++i;
        } else {
            return fail(i);
        }
        if (!query.steps.empty() && (query.steps.back().kind == Step::Kind::Attribute || query.steps.back().kind == Step::Kind::Text)) {
            if (error)
                *error = PathText::tr("@name and text() can only be the last step of an XPath.");
            return std::nullopt;
        }
        const qsizetype start = i;
        // The step's name, then its predicates.
        while (i < p.size() && p[i] != QLatin1Char('/') && p[i] != QLatin1Char('['))
            ++i;
        const QString name = p.mid(start, i - start).trimmed();
        if (name.isEmpty())
            return fail(start);
        if (name == QLatin1String("text()")) {
            step.kind = Step::Kind::Text;
        } else if (name.startsWith(QLatin1Char('@'))) {
            if (name.size() < 2)
                return fail(start);
            step.kind = Step::Kind::Attribute;
            step.name = localName(name.mid(1));
        } else {
            if (name != QLatin1String("*") && !name.front().isLetter() && name.front() != QLatin1Char('_'))
                return fail(start);
            step.kind = Step::Kind::Name;
            step.name = name == QLatin1String("*") ? name : localName(name);
        }
        while (i < p.size() && p[i] == QLatin1Char('[')) {
            const qsizetype close = closingBracket(p, i);
            if (close < 0)
                return fail(i);
            const QString inner = p.mid(i + 1, close - i - 1).trimmed();
            const auto predicate = parseXPathPredicate(inner);
            if (!predicate || step.kind != Step::Kind::Name) {
                if (error)
                    *error = PathText::tr("The XPath condition [%1] is not supported.").arg(inner);
                return std::nullopt;
            }
            step.predicates.push_back(*predicate);
            i = close + 1;
        }
        if (i < p.size() && p[i] != QLatin1Char('/'))
            return fail(i);
        query.steps.push_back(step);
    }
    return query;
}

std::optional<Query> parse(const QString &text, QString *error)
{
    const QString trimmed = text.trimmed();
    if (trimmed.startsWith(QLatin1Char('$')))
        return parseJsonPath(trimmed, error);
    if (trimmed.startsWith(QLatin1Char('/')))
        return parseXPath(trimmed, error);
    if (error)
        *error = PathText::tr("A path starts with $ (JSONPath, e.g. $.users[*].name) or / (XPath, e.g. //user/@id).");
    return std::nullopt;
}

Literal plainValue(const QString &raw)
{
    const QString text = raw.trimmed();
    if (const auto literal = parseLiteral(text); literal && literal->type != Literal::Type::String)
        return *literal;
    return {Literal::Type::String, text, 0};
}

bool compare(const Literal &actual, Condition::Op op, const Literal &wanted)
{
    using Op = Condition::Op;
    const auto order = [op](int c) {
        switch (op) {
        case Op::Equal: return c == 0;
        case Op::NotEqual: return c != 0;
        case Op::Less: return c < 0;
        case Op::LessEqual: return c <= 0;
        case Op::Greater: return c > 0;
        case Op::GreaterEqual: return c >= 0;
        case Op::Exists: return true;
        }
        return false;
    };
    switch (wanted.type) {
    case Literal::Type::Number: {
        double number = 0;
        if (actual.type == Literal::Type::Number) {
            number = actual.number;
        } else if (actual.type == Literal::Type::String) {
            bool ok = false;
            number = actual.text.trimmed().toDouble(&ok);
            if (!ok)
                return op == Op::NotEqual;
        } else {
            return op == Op::NotEqual;
        }
        return order(number < wanted.number ? -1 : number > wanted.number ? 1 : 0);
    }
    case Literal::Type::String:
        if (actual.type != Literal::Type::String && actual.type != Literal::Type::Number)
            return op == Op::NotEqual;
        return order(QString::compare(actual.text, wanted.text));
    case Literal::Type::Bool:
    case Literal::Type::Null: {
        const bool same = actual.type == wanted.type && (wanted.type == Literal::Type::Null || actual.number == wanted.number);
        return op == Op::Equal ? same : op == Op::NotEqual ? !same : false;
    }
    case Literal::Type::None:
        break;
    }
    return false;
}

} // namespace ValuePath

// ---------------------------------------------------------------- API extract rules

namespace JsonPath {

QList<QJsonValue> select(const QJsonValue &root, const QString &path, QString *error)
{
    const auto query = ValuePath::parseJsonPath(path, error);
    if (!query)
        return {};
    QList<QJsonValue> values;
    for (const JsonNode &node : ValuePath::evaluate(JsonModel{root}, *query))
        values << node.value;
    return values;
}

QString selectText(const QByteArray &json, const QString &path, bool *found, QString *error)
{
    if (found)
        *found = false;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (document.isNull()) {
        if (error)
            *error = PathText::tr("The answer is no valid JSON: %1").arg(parseError.errorString());
        return {};
    }
    const QJsonValue root = document.isObject() ? QJsonValue(document.object()) : QJsonValue(document.array());
    const QList<QJsonValue> matches = select(root, path, error);
    if (matches.isEmpty())
        return {};
    if (found)
        *found = true;
    const QJsonValue &v = matches.first();
    if (v.isString())
        return v.toString();
    if (v.isBool())
        return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (v.isDouble()) {
        const double d = v.toDouble();
        return d == double(qint64(d)) ? QString::number(qint64(d)) : QString::number(d, 'g', 17);
    }
    if (v.isNull())
        return {};
    return QString::fromUtf8(v.isObject() ? QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact)
                                          : QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact));
}

} // namespace JsonPath

namespace XPath {

QStringList select(const QByteArray &xml, const QString &path, QString *error)
{
    const auto query = ValuePath::parseXPath(path, error);
    if (!query)
        return {};
    const std::unique_ptr<XmlNode> document = parseXml(xml, error);
    if (!document)
        return {};
    const XmlModel model{document.get()};
    QStringList values;
    for (const XmlRef &node : ValuePath::evaluate(model, *query)) {
        if (node.node != document.get())
            values << model.string(node);
    }
    return values;
}

} // namespace XPath

} // namespace wplus
