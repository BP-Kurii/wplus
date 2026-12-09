#pragma once

#include "core/wplus_core_export.h"

#include <QtGlobal>

#include <utility>

namespace wplus {

class Document;

// Lines and columns as people count them (both from 1; a column is a character, i.e. a grapheme
// cluster, like the status bar's "Col"), for the command line and "file:line:column"
// arguments. Lines beyond the end give the end; columns beyond a line's end give the line's end.
// Only for the indexed part of a huge file (-1 beyond it).
WPLUS_CORE_EXPORT qint64 offsetOfLineColumn(const Document &document, qint64 line, qint64 column = 1);
// The line and column of `offset` ({-1, -1} beyond the indexed part).
WPLUS_CORE_EXPORT std::pair<qint64, qint64> lineColumnOf(const Document &document, qint64 offset);
// Where line `line` (from 1) ends, before its line break.
WPLUS_CORE_EXPORT qint64 lineEndOffset(const Document &document, qint64 line);

} // namespace wplus
