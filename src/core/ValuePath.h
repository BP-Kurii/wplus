#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QJsonValue>
#include <QList>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <optional>
#include <stop_token>
#include <vector>

namespace wplus {

// JSONPath and XPath subsets: one parser and one evaluation for
// the API's extract rules (on JSON/XML answers) and the structure queries of the find dialog
// (on a document's structure tree, src/editor/StructureQuery).
//
// JSONPath: $ (root), .name, ['name'] / ["name"], [n] (negative: from the end), [*] and .*,
// ..name / ..* / ..[n] (descendants), filters [?(@.a.b == 'x' && @.n > 3)], [?(@.a)] (exists),
// [?(@ > 3)] (the item itself); comparisons == != < <= > >= with 'text', "text", numbers,
// true, false, null.
// XPath: /a/b (from the root), //b (anywhere below), * for any element, prefixes ignored
// (local names), predicates [n], [last()], [@a], [@a='v'], [b='v'], [b/c='v'], [text()='v'],
// [.='v'], with < <= > >= != too and joined by "and"; a last step @name (an attribute) or
// text(). Positions count among the matching children of each parent, like in XPath.
namespace ValuePath {

// A value in a condition, or the value of a node.
struct Literal
{
    enum class Type : quint8 { None, String, Number, Bool, Null };
    Type type = Type::None; // None: no value (an object, array or element without text)
    QString text;           // String: the text; Number: as written
    double number = 0;      // Number; Bool: 1 or 0
};

struct Condition
{
    enum class Op : quint8 { Exists, Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual };
    Op op = Op::Exists;
    QStringList path;       // names from the node; empty: the node itself
    bool attribute = false; // XPath: the last name of `path` is an attribute (@a)
    bool text = false;      // XPath: text() of what `path` leads to
    Literal value;
};

struct Predicate // XPath
{
    enum class Kind : quint8 { Position, Last, Conditions };
    Kind kind = Kind::Conditions;
    int position = 0;                  // 1-based
    std::vector<Condition> conditions; // all must hold
};

struct Step
{
    enum class Kind : quint8 { Name, Index, All, Filter, Attribute, Text };
    Kind kind = Kind::Name;
    bool descendants = false;           // JSONPath "..", XPath "//"
    QString name;                       // Name ("*": any element in XPath), Attribute
    int index = 0;                      // Index (JSONPath)
    std::vector<Condition> conditions;  // Filter (JSONPath): all must hold
    std::vector<Predicate> predicates;  // XPath element steps
};

struct Query
{
    enum class Language : quint8 { JsonPath, XPath };
    Language language = Language::JsonPath;
    std::vector<Step> steps;
};

// "$..." is JSONPath, "/..." XPath. nullopt and `error` for a bad path.
WPLUS_CORE_EXPORT std::optional<Query> parse(const QString &text, QString *error = nullptr);
WPLUS_CORE_EXPORT std::optional<Query> parseJsonPath(const QString &text, QString *error = nullptr);
WPLUS_CORE_EXPORT std::optional<Query> parseXPath(const QString &text, QString *error = nullptr);
// A value written in a file without quotes: a number, true/false, null, else text
// (YAML/INI values, XML text and attributes).
WPLUS_CORE_EXPORT Literal plainValue(const QString &text);
// Does `actual` stand in relation `op` to `wanted`? Numbers compare as numbers (also text
// that is a number), text as text; true/false/null only equal themselves.
WPLUS_CORE_EXPORT bool compare(const Literal &actual, Condition::Op op, const Literal &wanted);

// Evaluates `query` on a tree. The model gives (all functions const):
//   using Node (cheap to copy), using Name; static constexpr bool kOrdered
//   Node root(); Name name(const QString &)
//   forEachChild(node, f), forEachDescendant(node, f): f(const Node &) in document order
//   bool nameIs(node, name); bool isArray(node); bool isElement(node) (XPath: not an attribute)
//   std::optional<Node> attribute(node, name); std::optional<Node> text(node)
//   Literal value(node)
//   qint64 order(node): document order and identity (only if kOrdered)
// The matches come in document order (kOrdered) without duplicates.
template <class Model>
std::vector<typename Model::Node> evaluate(const Model &model, const Query &query, std::stop_token stop = {});

// ---------------------------------------------------------------- evaluation

namespace detail {

template <class Model>
void finish(const Model &model, std::vector<typename Model::Node> &nodes)
{
    if constexpr (Model::kOrdered) {
        const auto before = [&](const auto &a, const auto &b) { return model.order(a) < model.order(b); };
        if (!std::is_sorted(nodes.begin(), nodes.end(), before)) // usually they are: no sorting
            std::sort(nodes.begin(), nodes.end(), before);
        nodes.erase(std::unique(nodes.begin(), nodes.end(), [&](const auto &a, const auto &b) { return model.order(a) == model.order(b); }),
                    nodes.end());
    }
}

// The nodes `path` leads to from `node` (several in XPath: any child of that name).
template <class Model>
void follow(const Model &model, const typename Model::Node &node, const Condition &condition, qsizetype from,
            std::vector<typename Model::Node> &out)
{
    const qsizetype last = condition.path.size() - (condition.attribute ? 1 : 0);
    if (from >= last) {
        if (condition.attribute) {
            if (auto attribute = model.attribute(node, model.name(condition.path.back())))
                out.push_back(*attribute);
        } else if (condition.text) {
            if (auto text = model.text(node))
                out.push_back(*text);
        } else {
            out.push_back(node);
        }
        return;
    }
    const auto name = model.name(condition.path[from]);
    model.forEachChild(node, [&](const typename Model::Node &child) {
        if (model.nameIs(child, name))
            follow(model, child, condition, from + 1, out);
    });
}

template <class Model>
bool holds(const Model &model, const typename Model::Node &node, const Condition &condition)
{
    std::vector<typename Model::Node> targets;
    follow(model, node, condition, 0, targets);
    if (condition.op == Condition::Op::Exists)
        return !targets.empty();
    return std::any_of(targets.begin(), targets.end(),
                       [&](const auto &target) { return compare(model.value(target), condition.op, condition.value); });
}

template <class Model>
bool holdsAll(const Model &model, const typename Model::Node &node, const std::vector<Condition> &conditions)
{
    return std::all_of(conditions.begin(), conditions.end(), [&](const Condition &c) { return holds(model, node, c); });
}

template <class Model>
void jsonStep(const Model &model, const typename Model::Node &context, const Step &step, const typename Model::Name &name,
              std::vector<typename Model::Node> &out)
{
    using Node = typename Model::Node;
    switch (step.kind) {
    case Step::Kind::Name:
        model.forEachChild(context, [&](const Node &child) {
            if (model.nameIs(child, name))
                out.push_back(child);
        });
        break;
    case Step::Kind::Index: {
        if (!model.isArray(context))
            break;
        int wanted = step.index;
        if (wanted < 0) {
            int count = 0;
            model.forEachChild(context, [&](const Node &) { ++count; });
            wanted += count;
        }
        int at = 0;
        model.forEachChild(context, [&](const Node &child) {
            if (at++ == wanted)
                out.push_back(child);
        });
        break;
    }
    case Step::Kind::All:
        model.forEachChild(context, [&](const Node &child) { out.push_back(child); });
        break;
    case Step::Kind::Filter:
        model.forEachChild(context, [&](const Node &child) {
            if (holdsAll(model, child, step.conditions))
                out.push_back(child);
        });
        break;
    case Step::Kind::Attribute:
    case Step::Kind::Text:
        break;
    }
}

template <class Model>
void xpathStep(const Model &model, const typename Model::Node &context, const Step &step, const typename Model::Name &name,
               std::vector<typename Model::Node> &out)
{
    using Node = typename Model::Node;
    if (step.kind == Step::Kind::Attribute) {
        if (auto attribute = model.attribute(context, name))
            out.push_back(*attribute);
        return;
    }
    if (step.kind == Step::Kind::Text) {
        if (auto text = model.text(context))
            out.push_back(*text);
        return;
    }
    const bool any = step.name == QLatin1String("*");
    std::vector<Node> group;
    model.forEachChild(context, [&](const Node &child) {
        if (model.isElement(child) && (any || model.nameIs(child, name)))
            group.push_back(child);
    });
    for (const Predicate &predicate : step.predicates) {
        if (group.empty())
            break;
        switch (predicate.kind) {
        case Predicate::Kind::Position:
            if (predicate.position >= 1 && predicate.position <= int(group.size()))
                group = {group[size_t(predicate.position - 1)]};
            else
                group.clear();
            break;
        case Predicate::Kind::Last:
            group = {group.back()};
            break;
        case Predicate::Kind::Conditions:
            std::erase_if(group, [&](const Node &n) { return !holdsAll(model, n, predicate.conditions); });
            break;
        }
    }
    out.insert(out.end(), group.begin(), group.end());
}

} // namespace detail

template <class Model>
std::vector<typename Model::Node> evaluate(const Model &model, const Query &query, std::stop_token stop)
{
    using Node = typename Model::Node;
    std::vector<Node> current{model.root()};
    for (const Step &step : query.steps) {
        if (stop.stop_requested())
            return {};
        std::vector<Node> contexts;
        if (step.descendants) {
            for (const Node &node : current) {
                contexts.push_back(node);
                model.forEachDescendant(node, [&](const Node &d) { contexts.push_back(d); });
            }
            if (current.size() > 1) // nested contexts can overlap
                detail::finish(model, contexts);
        } else {
            contexts = std::move(current);
        }
        const auto name = model.name(step.name);
        std::vector<Node> next;
        for (const Node &context : contexts) {
            if (query.language == Query::Language::XPath)
                detail::xpathStep(model, context, step, name, next);
            else
                detail::jsonStep(model, context, step, name, next);
        }
        if (step.descendants || contexts.size() > 1)
            detail::finish(model, next);
        current = std::move(next);
    }
    return current;
}

} // namespace ValuePath

// The API's extract rules on whole JSON/XML answers.
namespace JsonPath {

// The matches in order; `error` for a bad path.
WPLUS_CORE_EXPORT QList<QJsonValue> select(const QJsonValue &root, const QString &path, QString *error = nullptr);
// The first match as text: strings as they are, numbers and booleans written, null empty,
// objects and arrays as compact JSON. Empty with `found` false when nothing matches.
WPLUS_CORE_EXPORT QString selectText(const QByteArray &json, const QString &path, bool *found = nullptr, QString *error = nullptr);

} // namespace JsonPath

namespace XPath {

// Element matches give their text content (also of children), attributes their value.
WPLUS_CORE_EXPORT QStringList select(const QByteArray &xml, const QString &path, QString *error = nullptr);

} // namespace XPath

} // namespace wplus
