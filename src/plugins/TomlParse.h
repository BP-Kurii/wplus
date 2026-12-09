#pragma once

// The TOML reader shared by the format (structure tree, checks) and the data converter
//. Internal to the TOML plugin.

#include <wplus/PluginApi.h>

#include <QStringList>

#include <atomic>
#include <vector>

namespace wplus::toml {

// Reads a whole TOML text. With `tree`, it gets the nodes (tables as sections, keys,
// arrays and inline tables), the errors and the multi-line strings as ranges. With `root`,
// it gets the data; `notes` collects what was changed on the way (dates as text ...).
// Returns false after the first error when only `root` is wanted.
bool parse(QByteArrayView text, const std::atomic_bool *cancelled, StructureTree *tree, DataValue *root, QStringList *notes,
           QString *firstError);

// The tokens of one line (line by line; multi-line strings come from the tree's ranges).
void highlightLine(QByteArrayView line, std::vector<Token> &tokens);

// A bare key ("name", "port-2") or one that needs quotes.
bool isBareKey(QStringView key);

} // namespace wplus::toml
