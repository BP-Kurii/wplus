#pragma once

#include "editor/wplus_editor_export.h"

#include "core/ValuePath.h"

#include <wplus/PluginApi.h>

#include <QString>

#include <stop_token>
#include <vector>

namespace wplus {

// XPath and JSONPath (ValuePath) on the parts of a binary file: the sections and fields
// of its format and of applied structures/templates (BinaryAnalysis). Parts are elements named
// like in the data inspector; "file[3]" also answers to "file" (positions as in XPath:
// //file[2]). Fields have their value as text ("42 (0x2A)" compares as 42, "DEFLATED (8)" as
// DEFLATED); every part has the attributes @offset, @size, @end and @type.
// Examples: //LocalFile/name, //file[method='DEFLATED']/name, //*[@size > 1000], $..width.
namespace BinaryQuery {

struct Match
{
    int region = -1; // index into BinaryStructure::regions
    qint64 start = 0;
    qint64 end = 0;
};

WPLUS_EDITOR_EXPORT std::vector<Match> run(const BinaryStructure &structure, const ValuePath::Query &query,
                                           std::stop_token stop = {});

// "/ZIP.bt @ 0x0/file[0]/name": the names from the top down.
WPLUS_EDITOR_EXPORT QString pathOf(const BinaryStructure &structure, int region);

// The value of a field as a condition compares it.
WPLUS_EDITOR_EXPORT ValuePath::Literal valueOf(const BinaryRegion &region);

} // namespace BinaryQuery

} // namespace wplus
