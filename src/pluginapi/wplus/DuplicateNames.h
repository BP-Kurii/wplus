#pragma once

// Names used twice in one place, header-only: keys of one JSON/YAML object, keys of
// one INI section, INI sections. Format plugins call it after building their structure tree.

#include "PluginApi.h"

#include <QByteArrayView>
#include <QHash>
#include <QString>

#include <algorithm>

namespace wplus {

namespace duplicate_names {
struct Key
{
    int parent;
    int kind; // sections and keys of an INI file share the top level
    QByteArrayView name;
    bool operator==(const Key &other) const { return parent == other.parent && kind == other.kind && name == other.name; }
};
inline size_t qHash(const Key &key, size_t seed = 0)
{
    return qHashMulti(seed, key.parent, key.kind, key.name);
}
} // namespace duplicate_names

// Adds a warning for every node whose name (key, section) an earlier node of the same kind
// under the same parent already has. `message` has %1 for the name. Trees with more than
// `maxNodes` nodes are not checked (time and memory); at most `maxErrors` errors in all.
inline void addDuplicateNameWarnings(StructureTree &tree, QByteArrayView text, const QString &message,
                                     size_t maxErrors = 1000, size_t maxNodes = 2'000'000)
{
    if (tree.nodes.size() > maxNodes)
        return;
    using Key = duplicate_names::Key;
    QHash<Key, int> seen;
    bool added = false;
    for (const StructureNode &node : tree.nodes) {
        if (node.nameStart < 0 || node.nameLength <= 0 || node.nameStart + node.nameLength > text.size())
            continue;
        const int kind = node.kind == StructureNode::Kind::Section ? 1 : 0;
        const Key key{node.parent, kind, text.sliced(node.nameStart, node.nameLength)};
        if (seen.contains(key)) {
            if (tree.errors.size() >= maxErrors)
                break;
            SyntaxError error;
            error.offset = node.nameStart;
            error.length = node.nameLength;
            error.message = QString(message).arg(QString::fromUtf8(key.name.toByteArray()));
            error.severity = SyntaxError::Severity::Warning;
            tree.errors.push_back(error);
            added = true;
        } else {
            seen.insert(key, 0);
        }
    }
    if (added)
        std::stable_sort(tree.errors.begin(), tree.errors.end(),
                         [](const SyntaxError &a, const SyntaxError &b) { return a.offset < b.offset; });
}

} // namespace wplus
