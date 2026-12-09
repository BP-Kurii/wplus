#pragma once

#include "editor/wplus_editor_export.h"

#include "editor/StructureValues.h"

#include <wplus/PluginApi.h>

#include <QHash>
#include <QJsonValue>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>
#include <vector>

namespace wplus {

// JSON Schema on the structure tree of JSON and YAML documents: checks, the keys and
// values a place allows (completion), and what the schema says about a key (tooltips). A subset
// of draft-07 and 2020-12: type, enum, const, properties, required, additionalProperties,
// patternProperties, propertyNames, min/maxProperties, dependentRequired (and draft-07
// dependencies with lists), items (also draft-07 lists and additionalItems), prefixItems,
// min/maxItems, uniqueItems, contains, minimum, maximum, exclusiveMinimum/Maximum (both
// drafts), multipleOf, min/maxLength, pattern, $ref (in the document, to other documents,
// $id, $defs and definitions), allOf, anyOf, oneOf, not, if/then/else, deprecated.
// "format" is not checked. Runs on any thread.
namespace JsonSchema {

// The schemas one document uses: documents by URI (file:///..., https://...).
class WPLUS_EDITOR_EXPORT Bundle
{
public:
    // Adds a schema document; its $id becomes a second name for it.
    void add(const QString &uri, const QJsonValue &schema);
    bool contains(const QString &uri) const;
    QString root;    // the URI of the schema the document is checked with
    QString name;    // shown to the user, e.g. "composer.json (SchemaStore)"

    // The schema a $ref leads to from document `base`; nullopt when its document is not loaded
    // (`missing` gets its URI) or the pointer does not exist.
    std::optional<QJsonValue> resolve(const QString &base, const QString &ref, QString *documentUri, QString *missing) const;
    const QJsonValue *document(const QString &uri) const;

private:
    QHash<QString, std::shared_ptr<const QJsonValue>> m_documents;
};

struct Result
{
    std::vector<SyntaxError> issues; // warnings (deprecated: hints), sorted by offset
    QStringList missing;             // documents $refs need that are not loaded yet
};

constexpr size_t kMaxIssues = 1000;

// Checks the document's first top-level value. `yaml`: YAML spellings of values.
WPLUS_EDITOR_EXPORT Result validate(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, bool yaml,
                                    const StructureValues::Decode &decode = {});

struct KeyHint
{
    QString name;
    QString detail; // the type and the first sentence of the description
    bool required = false;
    bool deprecated = false;
};

struct ValueHint
{
    ValuePath::Literal value; // from enum, const, default, examples, or true/false
    QString detail;
};

// What may be written at a place: the keys of the object `container` (-1: the top level; a
// list: a new item of it) that are not there yet, required ones first; or with `key` the
// values of that member of it.
WPLUS_EDITOR_EXPORT std::vector<KeyHint> keyHints(const Bundle &bundle, const StructureTree &tree, QByteArrayView text,
                                                  int container, const StructureValues::Decode &decode = {});
WPLUS_EDITOR_EXPORT std::vector<ValueHint> valueHints(const Bundle &bundle, const StructureTree &tree, QByteArrayView text,
                                                      int container, const QString &key,
                                                      const StructureValues::Decode &decode = {});
// What the schema says about node `node` (its title, type, allowed values, description), as
// plain text with line breaks; empty if nothing.
WPLUS_EDITOR_EXPORT QString describe(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, int node,
                                     const StructureValues::Decode &decode = {});

} // namespace JsonSchema

} // namespace wplus
