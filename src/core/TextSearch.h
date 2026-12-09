#pragma once

#include "core/wplus_core_export.h"

#include "PieceTable.h"
#include "SearchPattern.h"

#include <functional>
#include <optional>
#include <stop_token>

namespace wplus {

struct SearchMatch
{
    qint64 offset = 0;
    qint64 length = 0;
    qint64 line = 0;      // line number, counted from the `firstLine` given to the search
    QStringList captures; // regular expressions only
};

// Searching a PieceTable. Text is read in chunks, never all at once, so this
// works for files of any size. Use it on a Document::snapshot() to search on
// another thread while the user keeps editing.
namespace TextSearch {

using MatchCallback = std::function<bool(const SearchMatch &)>; // return false to stop

// Reports, in order, every match that starts in [from, to). Lines are always
// matched as a whole, so ^, $ and word boundaries see the complete line.
// `firstLine` is the line number of the line that contains `from`.
// Lines longer than 4 MiB are searched in 4 MiB pieces.
WPLUS_CORE_EXPORT void forEachMatch(const PieceTable &text, const SearchPattern &pattern, qint64 from, qint64 to,
                  const MatchCallback &onMatch, qint64 firstLine = 0, std::stop_token stop = {},
                  const std::function<void(qint64 position)> &progress = {});

// The next match after `from` (forward: starting at or after it; backward:
// starting before it). With `wrapAround`, the search continues at the other
// end of the text and `*wrapped` is set.
WPLUS_CORE_EXPORT std::optional<SearchMatch> findNext(const PieceTable &text, const SearchPattern &pattern, qint64 from, bool forward,
                                    bool wrapAround, bool *wrapped = nullptr, std::stop_token stop = {});

// Offset of the start of the line that contains `offset`.
WPLUS_CORE_EXPORT qint64 lineStart(const PieceTable &text, qint64 offset);

} // namespace TextSearch

} // namespace wplus
