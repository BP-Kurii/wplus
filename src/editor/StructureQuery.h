#pragma once

#include "editor/wplus_editor_export.h"

#include "core/ValuePath.h"

#include <wplus/PluginApi.h>

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

#include <functional>
#include <stop_token>
#include <vector>

namespace wplus {

// Structure queries: JSONPath or XPath (see ValuePath) on a document's structure tree,
// for every format that builds one (JSON, YAML, INI: JSONPath; XML, HTML: XPath). The matches
// are text ranges. Runs on any thread; linear in the size of the tree, names are compared as
// bytes.
namespace StructureQuery {

struct Match
{
    qint64 start = 0; // byte offsets in the document
    qint64 end = 0;
    int node = -1;    // index into StructureTree::nodes
};

struct Options
{
    bool caseInsensitiveNames = false;                // HTML element and attribute names
    std::function<QByteArray(const QString &)> encode; // names into document bytes; default UTF-8
    std::function<QString(QByteArrayView)> decode;     // document bytes into text; default UTF-8
};

// `text` is the whole document the tree was built from. The matches come in document order.
WPLUS_EDITOR_EXPORT std::vector<Match> run(const StructureTree &tree, QByteArrayView text, const ValuePath::Query &query,
                                           const Options &options = {}, std::stop_token stop = {});

} // namespace StructureQuery

} // namespace wplus
