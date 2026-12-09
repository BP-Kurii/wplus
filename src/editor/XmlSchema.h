#pragma once

#include "editor/wplus_editor_export.h"

#include "editor/StructureValues.h"

#include <wplus/PluginApi.h>

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

namespace wplus {

// XML Schema (XSD 1.0) on the structure tree of XML documents: checks, the elements,
// attributes and values a place allows (completion), and the documentation of an element or
// attribute (tooltips). A subset: global and local elements, element refs, complexType and
// simpleType (named and anonymous), sequence/choice/all with minOccurs/maxOccurs, groups, any,
// mixed, simpleContent and complexContent (extension, restriction), attributes (use, fixed),
// attributeGroups, anyAttribute, simple types (restriction with enumeration, pattern, lengths,
// bounds; list; union) and the common built-in types, namespaces, include and import.
// Substitution groups: the members of a head are allowed in its place; an abstract head also
// accepts names the schema does not know (MSBuild's custom properties). Not supported:
// identity constraints (key, keyref, unique), redefine, XSD 1.1. Runs on any thread.
namespace XmlSchema {

struct Document; // a parsed XSD file

class WPLUS_EDITOR_EXPORT Bundle
{
public:
    // Adds a schema document; false and `error` if it is no XSD.
    bool add(const QString &uri, const QByteArray &xsd, QString *error = nullptr);
    bool contains(const QString &uri) const;
    // The include/import locations of the documents that are not loaded yet (resolved URIs).
    QStringList missing() const;

    QString root;              // the URI of the main schema
    QString name;              // shown to the user, e.g. "pom.xml (Maven)"
    bool anyNamespace = false; // compare local names only (documents without the schema's namespace)
    bool lenientAttributes = false; // unknown attributes are fine (MSBuild: metadata as attributes)

    // Internal: the documents and their global declarations.
    std::vector<std::shared_ptr<const Document>> documents;
    QHash<QString, const void *> globals;                // "kind|namespace|name" -> declaration
    QHash<QString, std::vector<const void *>> members;   // substitution group head -> members
};

struct Result
{
    std::vector<SyntaxError> issues; // warnings, sorted by offset
};

constexpr size_t kMaxIssues = 1000;

WPLUS_EDITOR_EXPORT Result validate(const Bundle &bundle, const StructureTree &tree, QByteArrayView text,
                                    const StructureValues::Decode &decode = {});

struct Hint
{
    QString name;   // an element or attribute name, or a value
    QString detail; // its type and the first sentence of its documentation
    bool required = false;
};

// The elements allowed as children of element `parent` (-1: the root element).
WPLUS_EDITOR_EXPORT std::vector<Hint> elementHints(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, int parent,
                                                   const StructureValues::Decode &decode = {});
// The attributes of a child element `element` of `parent` (-1: the root), and the values of
// its attribute `attribute`.
WPLUS_EDITOR_EXPORT std::vector<Hint> attributeHints(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, int parent,
                                                     const QString &element, const StructureValues::Decode &decode = {});
WPLUS_EDITOR_EXPORT std::vector<Hint> valueHints(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, int parent,
                                                 const QString &element, const QString &attribute,
                                                 const StructureValues::Decode &decode = {});
// What the schema says about element or attribute node `node`; empty if nothing.
WPLUS_EDITOR_EXPORT QString describe(const Bundle &bundle, const StructureTree &tree, QByteArrayView text, int node,
                                     const StructureValues::Decode &decode = {});

} // namespace XmlSchema

} // namespace wplus
