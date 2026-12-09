// Multiple cursors and column selection of EditorView. The caret/anchor stay the
// primary cursor, so everything that knows only one cursor keeps working; the extra cursors
// live in m_extraCursors and are handled here: keys, edits, the clipboard, Alt+drag.

#include "EditorView.h"

#include "core/LineDecoder.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QKeyEvent>

#include <algorithm>

namespace wplus {

namespace {

constexpr int kMaxCursors = 10000; // a column selection over more lines is cut there

} // namespace

std::vector<EditorView::MultiCursor> EditorView::allCursors() const
{
    std::vector<MultiCursor> all;
    all.reserve(m_extraCursors.size() + 1);
    all.push_back({m_anchor, m_caret, m_desiredX, true});
    for (MultiCursor cursor : m_extraCursors) {
        cursor.primary = false;
        all.push_back(cursor);
    }
    return all;
}

void EditorView::setCursors(std::vector<MultiCursor> all)
{
    const qint64 size = m_document->size();
    for (MultiCursor &cursor : all) {
        cursor.anchor = std::clamp<qint64>(cursor.anchor, 0, size);
        cursor.caret = std::clamp<qint64>(cursor.caret, 0, size);
    }
    std::stable_sort(all.begin(), all.end(), [](const MultiCursor &a, const MultiCursor &b) { return a.start() < b.start(); });
    // Cursors that touch or overlap become one.
    std::vector<MultiCursor> merged;
    for (const MultiCursor &cursor : all) {
        if (!merged.empty()) {
            MultiCursor &last = merged.back();
            const bool same = cursor.start() == last.start() && cursor.end() == last.end();
            if (same || cursor.start() < last.end()) {
                const qint64 start = std::min(last.start(), cursor.start());
                const qint64 end = std::max(last.end(), cursor.end());
                const bool forward = last.caret >= last.anchor;
                last.anchor = forward ? start : end;
                last.caret = forward ? end : start;
                last.primary = last.primary || cursor.primary;
                continue;
            }
        }
        merged.push_back(cursor);
    }
    auto primary = std::find_if(merged.begin(), merged.end(), [](const MultiCursor &c) { return c.primary; });
    if (primary == merged.end())
        primary = merged.end() - 1;
    m_anchor = primary->anchor;
    m_caret = primary->caret;
    m_desiredX = primary->desiredX;
    m_extraCursors.clear();
    for (auto it = merged.begin(); it != merged.end(); ++it) {
        if (it != primary)
            m_extraCursors.push_back(*it);
    }
    if (!m_keepColumn)
        m_columnActive = false;
    clearInlineSuggestion();
    ensureCaretVisible();
    restartBlinking();
    emit caretPositionChanged();
    viewport()->update();
}

std::vector<EditorView::Cursor> EditorView::cursors() const
{
    std::vector<Cursor> result;
    for (const MultiCursor &cursor : allCursors())
        result.push_back({cursor.anchor, cursor.caret});
    std::sort(result.begin(), result.end(),
              [](const Cursor &a, const Cursor &b) { return std::min(a.anchor, a.caret) < std::min(b.anchor, b.caret); });
    return result;
}

void EditorView::addCursor(qint64 anchor, qint64 caret)
{
    std::vector<MultiCursor> all = allCursors();
    for (MultiCursor &cursor : all)
        cursor.primary = false;
    all.push_back({anchor, caret, -1, true});
    setCursors(std::move(all));
}

void EditorView::clearExtraCursors()
{
    if (m_extraCursors.empty())
        return;
    m_extraCursors.clear();
    m_columnActive = false;
    emit caretPositionChanged();
    viewport()->update();
}

void EditorView::addCursorVertically(int direction)
{
    std::vector<MultiCursor> all = allCursors();
    // From the topmost or the bottommost cursor, at the primary cursor's x.
    const MultiCursor &edge = *std::max_element(all.begin(), all.end(), [direction](const MultiCursor &a, const MultiCursor &b) {
        return direction > 0 ? a.caret < b.caret : a.caret > b.caret;
    });
    const LineLayout layout = layoutAt(edge.caret);
    auto [row, x] = rowAndX(layout, edge.caret);
    if (m_desiredX >= 0)
        x = m_desiredX;
    LineLayout target = layout;
    if (direction > 0) {
        if (row + 1 < layout.rowCount()) {
            ++row;
        } else if (const qint64 next = nextLineStart(layout); next >= 0) {
            target = layoutAt(next);
            row = 0;
        } else {
            return;
        }
    } else {
        if (row > 0) {
            --row;
        } else if (const qint64 previous = previousLineStart(layout.start); previous >= 0) {
            target = layoutAt(previous);
            row = target.rowCount() - 1;
        } else {
            return;
        }
    }
    const qint64 offset = offsetAtRowX(target, row, x);
    for (MultiCursor &cursor : all)
        cursor.primary = false;
    all.push_back({offset, offset, x, true});
    setCursors(std::move(all));
}

bool EditorView::addNextOccurrence()
{
    if (!hasSelection()) { // first the word at the caret
        const auto [start, end] = wordRangeAt(m_caret);
        if (start == end)
            return false;
        if (m_extraCursors.empty()) {
            m_anchor = start;
            moveCaret(end, true);
        } else {
            std::vector<MultiCursor> all = allCursors();
            all.front().anchor = start;
            all.front().caret = end;
            setCursors(std::move(all));
        }
        return true;
    }
    const QByteArray needle = m_document->read(selectionStart(), selectionEnd() - selectionStart());
    if (needle.isEmpty() || m_document->size() > 64 * 1024 * 1024)
        return false;
    const QByteArray text = m_document->read(0, m_document->size());
    std::vector<MultiCursor> all = allCursors();
    qint64 after = 0;
    for (const MultiCursor &cursor : all)
        after = std::max(after, cursor.end());
    const auto taken = [&all](qint64 at) {
        return std::any_of(all.begin(), all.end(), [at](const MultiCursor &c) { return c.start() == at; });
    };
    qint64 found = text.indexOf(needle, after);
    if (found < 0 || taken(found))
        found = text.indexOf(needle, 0); // around from the start
    while (found >= 0 && taken(found))
        found = text.indexOf(needle, found + 1);
    if (found < 0)
        return false;
    for (MultiCursor &cursor : all)
        cursor.primary = false;
    all.push_back({found, found + needle.size(), -1, true});
    setCursors(std::move(all));
    return true;
}

void EditorView::selectColumn(qint64 from, qint64 to)
{
    const LineLayout fromLayout = layoutAt(from);
    const LineLayout toLayout = layoutAt(to);
    columnSelect(fromLayout.start, rowAndX(fromLayout, from).second, toLayout.start, rowAndX(toLayout, to).second);
}

void EditorView::columnSelect(qint64 fromLine, qreal fromX, qint64 toLine, qreal toX)
{
    const qint64 first = std::min(fromLine, toLine);
    const qint64 last = std::max(fromLine, toLine);
    std::vector<MultiCursor> all;
    LineLayout layout = layoutAt(first);
    while (int(all.size()) < kMaxCursors) {
        // The first visual row of each line: columns of wrapped lines follow the text, not the window.
        all.push_back({offsetAtRowX(layout, 0, fromX), offsetAtRowX(layout, 0, toX), toX, layout.start == toLine});
        if (layout.start >= last)
            break;
        const qint64 next = nextLineStart(layout);
        if (next < 0 || next > last)
            break;
        layout = layoutAt(next);
    }
    m_columnActive = true;
    m_columnAnchorLine = fromLine;
    m_columnAnchorX = fromX;
    m_columnHeadLine = toLine;
    m_columnHeadX = toX;
    m_keepColumn = true;
    setCursors(std::move(all));
    m_keepColumn = false;
}

// Alt+Shift+arrows: the column selection grows from where it started.
void EditorView::moveColumnHead(int key)
{
    if (!m_columnActive) {
        const LineLayout layout = layoutAt(m_caret);
        m_columnAnchorLine = m_columnHeadLine = layout.start;
        m_columnAnchorX = m_columnHeadX = rowAndX(layout, m_caret).second;
    }
    const LineLayout head = layoutAt(m_columnHeadLine);
    switch (key) {
    case Qt::Key_Up:
        if (const qint64 previous = previousLineStart(head.start); previous >= 0)
            m_columnHeadLine = previous;
        break;
    case Qt::Key_Down:
        if (const qint64 next = nextLineStart(head); next >= 0)
            m_columnHeadLine = next;
        break;
    case Qt::Key_Left:
        m_columnHeadX = std::max<qreal>(0, m_columnHeadX - m_spaceWidth);
        break;
    case Qt::Key_Right:
        m_columnHeadX += m_spaceWidth;
        break;
    default:
        return;
    }
    columnSelect(m_columnAnchorLine, m_columnAnchorX, m_columnHeadLine, m_columnHeadX);
}

void EditorView::editAtCursors(const std::function<CursorEdit(const MultiCursor &cursor, int index)> &edit)
{
    if (m_document->isReadOnly())
        return;
    std::vector<MultiCursor> all = allCursors();
    std::stable_sort(all.begin(), all.end(), [](const MultiCursor &a, const MultiCursor &b) { return a.start() < b.start(); });
    std::vector<CursorEdit> edits;
    edits.reserve(all.size());
    const qint64 size = m_document->size();
    for (size_t i = 0; i < all.size(); ++i) {
        CursorEdit change = edit(all[i], int(i));
        change.start = std::clamp<qint64>(change.start, 0, size);
        change.end = std::clamp<qint64>(change.end, change.start, size);
        // Overlapping another cursor's edit (e.g. Backspace at two neighbouring cursors): only
        // the part after the previous one.
        if (!edits.empty() && change.start < edits.back().end)
            change.start = std::min(edits.back().end, change.end);
        edits.push_back(std::move(change));
    }
    m_document->breakUndoGroup();
    m_document->beginCompoundEdit(); // one undo step for all cursors
    for (size_t i = edits.size(); i-- > 0;) {
        const CursorEdit &change = edits[i];
        if (change.end > change.start || !change.text.isEmpty())
            m_document->replace(change.start, change.end - change.start, change.text);
    }
    m_document->endCompoundEdit();
    m_document->breakUndoGroup();
    // Each cursor after its own edit.
    qint64 delta = 0;
    for (size_t i = 0; i < all.size(); ++i) {
        const CursorEdit &change = edits[i];
        const qint64 position = change.start + delta + change.text.size();
        delta += change.text.size() - (change.end - change.start);
        all[i].anchor = all[i].caret = position;
        all[i].desiredX = -1;
    }
    setCursors(std::move(all));
}

bool EditorView::handleMultiCursorKey(QKeyEvent *event)
{
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    const bool control = event->modifiers() & Qt::ControlModifier;
    const bool alt = event->modifiers() & Qt::AltModifier;
    const int key = event->key();

    // Also with one cursor: add cursors, extend a column selection.
    if (control && alt && (key == Qt::Key_Up || key == Qt::Key_Down)) {
        addCursorVertically(key == Qt::Key_Up ? -1 : 1);
        return true;
    }
    if (alt && shift && !control && (key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_Left || key == Qt::Key_Right)) {
        moveColumnHead(key);
        return true;
    }
    if (control && !alt && !shift && key == Qt::Key_D) {
        addNextOccurrence();
        return true;
    }
    if (m_extraCursors.empty())
        return false;

    if (key == Qt::Key_Escape) {
        clearExtraCursors();
        return true;
    }
    const auto move = [&](const std::function<qint64(MultiCursor &)> &to, bool vertical) {
        std::vector<MultiCursor> all = allCursors();
        for (MultiCursor &cursor : all) {
            const qint64 position = to(cursor);
            cursor.caret = position;
            if (!shift)
                cursor.anchor = position;
            if (!vertical)
                cursor.desiredX = -1;
        }
        setCursors(std::move(all));
    };
    const auto vertical = [this](MultiCursor &cursor, int direction) {
        LineLayout layout = layoutAt(cursor.caret);
        auto [row, x] = rowAndX(layout, cursor.caret);
        if (cursor.desiredX < 0)
            cursor.desiredX = x;
        if (direction > 0) {
            if (row + 1 < layout.rowCount())
                ++row;
            else if (const qint64 next = nextLineStart(layout); next >= 0) {
                layout = layoutAt(next);
                row = 0;
            }
        } else {
            if (row > 0)
                --row;
            else if (const qint64 previous = previousLineStart(layout.start); previous >= 0) {
                layout = layoutAt(previous);
                row = layout.rowCount() - 1;
            }
        }
        return offsetAtRowX(layout, row, cursor.desiredX);
    };
    const bool readOnly = m_document->isReadOnly();
    switch (key) {
    case Qt::Key_Left:
        move([&](MultiCursor &c) {
            if (c.anchor != c.caret && !shift && !control)
                return c.start();
            return control ? wordBoundary(c.caret, -1) : previousBoundary(c.caret);
        }, false);
        return true;
    case Qt::Key_Right:
        move([&](MultiCursor &c) {
            if (c.anchor != c.caret && !shift && !control)
                return c.end();
            return control ? wordBoundary(c.caret, 1) : nextBoundary(c.caret);
        }, false);
        return true;
    case Qt::Key_Up:
    case Qt::Key_Down:
        if (control)
            return false; // scrolling
        move([&](MultiCursor &c) { return vertical(c, key == Qt::Key_Down ? 1 : -1); }, true);
        return true;
    case Qt::Key_Home:
        if (control)
            break;
        move([&](MultiCursor &c) {
            const LineLayout layout = layoutAt(c.caret);
            int i = 0;
            while (i < int(layout.units.size()) && layout.units[size_t(i)].kind == DisplayUnit::Kind::Text
                   && (layout.units[size_t(i)].codePoint == U' ' || layout.units[size_t(i)].codePoint == U'\t'))
                ++i;
            const qint64 indented = layout.start + (i < int(layout.units.size()) ? layout.units[size_t(i)].byteOffset : layout.bytes.size());
            return c.caret == indented || !m_settings.smartHome ? layout.start : indented;
        }, false);
        return true;
    case Qt::Key_End:
        if (control)
            break;
        move([&](MultiCursor &c) { return layoutAt(c.caret).decodedEnd; }, false);
        return true;
    case Qt::Key_Backspace:
        if (!readOnly) {
            editAtCursors([&](const MultiCursor &c, int) {
                if (c.anchor != c.caret)
                    return CursorEdit{c.start(), c.end(), {}};
                return CursorEdit{control ? wordBoundary(c.caret, -1) : previousBoundary(c.caret), c.caret, {}};
            });
        }
        return true;
    case Qt::Key_Delete:
        if (!readOnly) {
            editAtCursors([&](const MultiCursor &c, int) {
                if (c.anchor != c.caret)
                    return CursorEdit{c.start(), c.end(), {}};
                return CursorEdit{c.caret, control ? wordBoundary(c.caret, 1) : nextBoundary(c.caret), {}};
            });
        }
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (!readOnly) {
            // A new line with the indentation of the cursor's line.
            const QByteArray ending = m_document->lineEnding() == Document::LineEnding::CRLF ? QByteArray("\r\n") : QByteArray("\n");
            editAtCursors([&](const MultiCursor &c, int) {
                const LineLayout layout = layoutAt(c.start());
                qsizetype indent = 0;
                while (indent < layout.bytes.size() && (layout.bytes[indent] == ' ' || layout.bytes[indent] == '\t'))
                    ++indent;
                return CursorEdit{c.start(), c.end(), ending + layout.bytes.left(std::min<qsizetype>(indent, c.start() - layout.start))};
            });
        }
        return true;
    case Qt::Key_Tab:
        if (!readOnly) {
            const QByteArray tab = tabText();
            editAtCursors([&](const MultiCursor &c, int) { return CursorEdit{c.start(), c.end(), tab}; });
        }
        return true;
    default:
        break;
    }
    // Typed text at every cursor (AltGr arrives as Ctrl+Alt on Windows).
    const bool altGr = control && alt;
    const QString text = event->text();
    if (!text.isEmpty() && (!control || altGr) && text.at(0).isPrint()) {
        if (!readOnly) {
            const QByteArray bytes = m_document->encodeText(text);
            const bool character = text.toUcs4().size() == 1; // overwrite mode replaces one
            editAtCursors([&](const MultiCursor &c, int) {
                return CursorEdit{c.start(), c.anchor == c.caret && character ? overwrittenEnd(c.caret) : c.end(), bytes};
            });
        }
        return true;
    }
    // Anything else (Page Up, Ctrl+Home ...) works with one cursor.
    clearExtraCursors();
    return false;
}

} // namespace wplus
