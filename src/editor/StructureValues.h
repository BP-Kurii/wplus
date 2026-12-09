#pragma once

#include "editor/wplus_editor_export.h"

#include "core/ValuePath.h"

#include "editor/StructureChildren.h"

#include <wplus/PluginApi.h>

#include <QByteArrayView>
#include <QString>

#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace wplus {

// The values and keys of structure tree nodes, read from the document's text: shared by the
// structure queries and the JSON Schema checks.
namespace StructureValues {

using Decode = std::function<QString(QByteArrayView)>; // document bytes into text; empty: UTF-8

// A scalar's value: after its name and the separator (YAML "key: v", XML name="v"), or the
// node itself when the name lies before it (JSON, INI). Without trailing blanks and commas.
WPLUS_EDITOR_EXPORT std::pair<qint64, qint64> valueRange(const StructureNode &node, QByteArrayView text);
// A quoted value: "..." with JSON escapes, '...' with '' for a quote. nullopt if not quoted.
WPLUS_EDITOR_EXPORT std::optional<QString> unquoted(const QString &text);
// &amp; &lt; &gt; &quot; &apos; &#n; &#xh;
WPLUS_EDITOR_EXPORT QString decodeEntities(const QString &text);
// The value of a scalar node (not XML): a quoted text, else a number, true/false, null or text.
// `yaml`: also YAML's spellings (~, empty, Null, True, FALSE ...).
WPLUS_EDITOR_EXPORT ValuePath::Literal scalarValue(const StructureNode &node, QByteArrayView text, bool yaml,
                                                   const Decode &decode = {});
// A node's key as text (JSON escapes decoded); empty if it has none.
WPLUS_EDITOR_EXPORT QString key(const StructureNode &node, QByteArrayView text, const Decode &decode = {});

// XML: the content of element `index`, after its start tag and before its end tag (empty for
// <empty/>); its attributes are the scalar children.
WPLUS_EDITOR_EXPORT std::pair<qint64, qint64> elementContent(const std::vector<StructureNode> &nodes,
                                                             const StructureChildren &children, QByteArrayView text, int index);
// XML: the element's own text, without its child elements, comments and processing
// instructions; CDATA sections as their text; entities decoded.
WPLUS_EDITOR_EXPORT QString ownText(const std::vector<StructureNode> &nodes, const StructureChildren &children,
                                    QByteArrayView text, int index, const Decode &decode = {});

} // namespace StructureValues

} // namespace wplus
