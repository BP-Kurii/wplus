#pragma once

#include "editor/wplus_editor_export.h"

#include <wplus/PluginApi.h>

#include <functional>
#include <optional>

namespace wplus {

// Edit > Comment and the context menu: comments on the lines a FormatRequest holds,
// with the markers of the document's format. Bytes outside the markers are never changed.
enum class CommentAction : quint8 {
    Toggle,      // every non-blank line commented: remove the markers, otherwise add them
    Add,         // a line comment on every non-blank line (at the smallest indentation)
    Remove,      // the line comment of every line that has one
    Block,       // the selection (or the line) between the block markers
    RemoveBlock, // the block markers around the selection or the caret
};

// The edit, or nullopt when there is nothing to do (no markers for this action, nothing commented).
WPLUS_EDITOR_EXPORT std::optional<FormatEdit> commentLines(const FormatRequest &request, const CommentSyntax &syntax,
                                                           CommentAction action);

// Edit > Line Operations. The block is the lines the selection touches (a selection
// that ends at a line start leaves that line out); `request.text` may hold more lines around
// it: MoveUp needs the line above, MoveDown the line below, Join of a single line the next
// one. Line endings stay at their positions, so a file keeps its (even mixed) endings.
enum class LineAction : quint8 {
    Duplicate,        // a copy of the block below it; the selection moves onto the copy
    MoveUp,           // swaps the block with the line above
    MoveDown,         // ... with the line below
    Join,             // the block's lines (or the line and the next) joined by one space
    RemoveDuplicates, // keeps the first of equal lines (anywhere in the block)
    TrimTrailing,     // spaces and tabs at the ends of the lines
    Reverse,          // the block's lines in the opposite order (line endings stay in place)
};

WPLUS_EDITOR_EXPORT std::optional<FormatEdit> editLineBlock(const FormatRequest &request, LineAction action);

// Tab / Shift+Tab on the block's lines: `unit` before every line that is not empty, or one
// level of indentation removed (a tab, or up to `tabWidth` spaces when `unit` is a tab, else
// up to the unit's spaces). A selection over several lines selects the whole block afterwards;
// otherwise the caret keeps its place in the text. nullopt when nothing changes.
WPLUS_EDITOR_EXPORT std::optional<FormatEdit> shiftLines(const FormatRequest &request, QByteArrayView unit, int tabWidth,
                                                         bool outdent);

// Edit > Blank Operations on the block's lines. Columns count characters (`utf8`:
// continuation bytes take none) with tab stops every `tabWidth` columns.
enum class TabConversion : quint8 {
    LeadingTabsToSpaces, // the indentation only: text keeps its tabs (TSV, strings)
    AllTabsToSpaces,
    LeadingSpacesToTabs, // the indentation as tabs (plus spaces for the rest)
};

WPLUS_EDITOR_EXPORT std::optional<FormatEdit> convertTabs(const FormatRequest &request, TabConversion conversion,
                                                          int tabWidth, bool utf8);

// Sorts the block's lines with `less` (stable); nullopt with fewer than two lines or no change.
WPLUS_EDITOR_EXPORT std::optional<FormatEdit> sortLines(const FormatRequest &request,
                                                        const std::function<bool(QByteArrayView, QByteArrayView)> &less);

} // namespace wplus
