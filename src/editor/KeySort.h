#pragma once

#include "editor/wplus_editor_export.h"

#include <wplus/PluginApi.h>

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

#include <functional>

namespace wplus {

// Sorting keys: the entries of JSON objects, YAML mappings and INI sections in the
// order of their keys, on all levels. Only the order changes: each entry keeps its text and
// formatting, the text between entries (commas, line breaks, blank lines) stays where it is,
// and comment lines directly above an entry move with it. Arrays, YAML sequences and the
// order of INI sections stay. Works on the structure tree; linear apart from the sorting.
namespace KeySort {

enum class Order { Ascending, Descending };

struct Result
{
    bool ok = false;
    QByteArray text;   // the whole document; as long as before
    int moved = 0;     // entries that changed place
    QString error;     // why nothing was sorted (e.g. syntax errors)
};

// "json", "yaml", "ini".
WPLUS_EDITOR_EXPORT bool supports(const QString &formatId);
// Sorts the entries that lie completely in [from, to) (the whole document: 0, size), among the
// places they had. `decode` turns key bytes into text (default UTF-8).
WPLUS_EDITOR_EXPORT Result sort(const StructureTree &tree, QByteArrayView text, const QString &formatId, qint64 from, qint64 to,
                                Order order, const std::function<QString(QByteArrayView)> &decode = {});
// A-Z ignoring case, with numbers as numbers ("item2" before "item10"); ties by case.
WPLUS_EDITOR_EXPORT int naturalCompare(QStringView a, QStringView b);

} // namespace KeySort

} // namespace wplus
