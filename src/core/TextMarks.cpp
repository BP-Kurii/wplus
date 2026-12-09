#include "TextMarks.h"

#include "Document.h"
#include "TextSearch.h"

#include <QUuid>

#include <algorithm>

namespace wplus {

namespace {

constexpr qint64 kForwardStep = 64 * 1024;

void sortNotes(std::vector<TextNote> &notes)
{
    std::stable_sort(notes.begin(), notes.end(), [](const TextNote &a, const TextNote &b) { return a.start < b.start; });
}

} // namespace

TextMarks::TextMarks(Document *document)
    : QObject(document)
    , m_document(document)
{
    connect(document, &Document::textEdited, this, &TextMarks::edited);
    connect(document, &Document::reset, this, &TextMarks::documentReset);
}

// ---------------------------------------------------------------- lines

qint64 TextMarks::lineStartOf(qint64 offset) const
{
    return TextSearch::lineStart(m_document->snapshot(), std::clamp<qint64>(offset, 0, m_document->size()));
}

qint64 TextMarks::nextLineStart(qint64 offset) const
{
    const qint64 size = m_document->size();
    for (qint64 position = std::clamp<qint64>(offset, 0, size); position < size; position += kForwardStep) {
        const QByteArray chunk = m_document->read(position, kForwardStep);
        if (const qsizetype newline = chunk.indexOf('\n'); newline >= 0)
            return position + newline + 1;
    }
    return size;
}

// ---------------------------------------------------------------- bookmarks

bool TextMarks::hasBookmark(qint64 lineStart) const
{
    return std::binary_search(m_bookmarks.begin(), m_bookmarks.end(), lineStart);
}

bool TextMarks::toggleBookmark(qint64 offset)
{
    const bool on = !hasBookmark(lineStartOf(offset));
    setBookmark(offset, on);
    return on;
}

void TextMarks::setBookmark(qint64 offset, bool on)
{
    const qint64 start = lineStartOf(offset);
    const auto it = std::lower_bound(m_bookmarks.begin(), m_bookmarks.end(), start);
    const bool present = it != m_bookmarks.end() && *it == start;
    if (present == on)
        return;
    if (on)
        m_bookmarks.insert(it, start);
    else
        m_bookmarks.erase(it);
    emit bookmarksChanged();
}

void TextMarks::addBookmarks(const std::vector<qint64> &offsets)
{
    if (offsets.empty())
        return;
    std::vector<qint64> starts = m_bookmarks;
    // Offsets come sorted from a search: a line's start is looked up once per line.
    qint64 lineBegin = -1;
    qint64 lineNext = -1;
    for (const qint64 offset : offsets) {
        if (offset < lineBegin || offset >= lineNext) {
            lineBegin = lineStartOf(offset);
            lineNext = nextLineStart(offset);
            if (lineNext == lineBegin) // the empty last line
                lineNext = lineBegin + 1;
            starts.push_back(lineBegin);
        }
    }
    std::sort(starts.begin(), starts.end());
    starts.erase(std::unique(starts.begin(), starts.end()), starts.end());
    if (starts != m_bookmarks) {
        m_bookmarks = std::move(starts);
        emit bookmarksChanged();
    }
}

void TextMarks::setBookmarks(const std::vector<qint64> &offsets)
{
    std::vector<qint64> starts;
    for (const qint64 offset : offsets) {
        if (offset >= 0 && offset <= m_document->size())
            starts.push_back(offset);
    }
    normalizeBookmarks(starts);
    if (starts != m_bookmarks) {
        m_bookmarks = std::move(starts);
        emit bookmarksChanged();
    }
}

void TextMarks::clearBookmarks()
{
    if (m_bookmarks.empty())
        return;
    m_bookmarks.clear();
    emit bookmarksChanged();
}

qint64 TextMarks::nextBookmark(qint64 offset, bool forward) const
{
    if (m_bookmarks.empty())
        return -1;
    const qint64 start = lineStartOf(offset);
    if (forward) {
        const auto it = std::upper_bound(m_bookmarks.begin(), m_bookmarks.end(), start);
        return it != m_bookmarks.end() ? *it : m_bookmarks.front();
    }
    const auto it = std::lower_bound(m_bookmarks.begin(), m_bookmarks.end(), start);
    return it != m_bookmarks.begin() ? *(it - 1) : m_bookmarks.back();
}

std::vector<std::pair<qint64, qint64>> TextMarks::bookmarkedLines() const
{
    std::vector<std::pair<qint64, qint64>> lines;
    lines.reserve(m_bookmarks.size());
    for (const qint64 start : m_bookmarks)
        lines.emplace_back(start, nextLineStart(start));
    return lines;
}

void TextMarks::normalizeBookmarks(std::vector<qint64> &bookmarks) const
{
    for (qint64 &bookmark : bookmarks)
        bookmark = lineStartOf(bookmark);
    std::sort(bookmarks.begin(), bookmarks.end());
    bookmarks.erase(std::unique(bookmarks.begin(), bookmarks.end()), bookmarks.end());
}

// ---------------------------------------------------------------- highlights

void TextMarks::insertHighlight(TextHighlight highlight)
{
    // Merge with ranges of the same style that overlap or touch.
    for (auto it = m_highlights.begin(); it != m_highlights.end();) {
        if (it->style == highlight.style && it->start <= highlight.end && it->end >= highlight.start) {
            highlight.start = std::min(highlight.start, it->start);
            highlight.end = std::max(highlight.end, it->end);
            it = m_highlights.erase(it);
        } else {
            ++it;
        }
    }
    const auto at = std::upper_bound(m_highlights.begin(), m_highlights.end(), highlight,
                                     [](const TextHighlight &a, const TextHighlight &b) { return a.start < b.start; });
    m_highlights.insert(at, highlight);
}

void TextMarks::addHighlight(qint64 start, qint64 end, int style)
{
    addHighlights({{start, end}}, style);
}

void TextMarks::addHighlights(const std::vector<std::pair<qint64, qint64>> &ranges, int style)
{
    if (style < 0 || style >= kStyles)
        return;
    const qint64 size = m_document->size();
    bool changed = false;
    if (ranges.size() > 64) {
        // Many ranges (all occurrences): merge in one pass instead of one by one.
        std::vector<TextHighlight> same;
        std::vector<TextHighlight> others;
        for (const TextHighlight &h : m_highlights)
            (h.style == style ? same : others).push_back(h);
        for (const auto &[start, end] : ranges) {
            const qint64 s = std::clamp<qint64>(start, 0, size);
            const qint64 e = std::clamp<qint64>(end, 0, size);
            if (e > s)
                same.push_back({s, e, style});
        }
        std::sort(same.begin(), same.end(), [](const TextHighlight &a, const TextHighlight &b) { return a.start < b.start; });
        std::vector<TextHighlight> merged;
        for (const TextHighlight &h : same) {
            if (!merged.empty() && h.start <= merged.back().end)
                merged.back().end = std::max(merged.back().end, h.end);
            else
                merged.push_back(h);
        }
        others.insert(others.end(), merged.begin(), merged.end());
        std::stable_sort(others.begin(), others.end(),
                         [](const TextHighlight &a, const TextHighlight &b) { return a.start < b.start; });
        changed = others != m_highlights;
        m_highlights = std::move(others);
    } else {
        for (const auto &[start, end] : ranges) {
            const qint64 s = std::clamp<qint64>(start, 0, size);
            const qint64 e = std::clamp<qint64>(end, 0, size);
            if (e > s) {
                insertHighlight({s, e, style});
                changed = true;
            }
        }
    }
    if (changed) {
        updateMaxLength();
        emit highlightsChanged();
    }
}

void TextMarks::removeHighlights(int style)
{
    const auto removed = std::remove_if(m_highlights.begin(), m_highlights.end(),
                                        [style](const TextHighlight &h) { return style < 0 || h.style == style; });
    if (removed == m_highlights.end())
        return;
    m_highlights.erase(removed, m_highlights.end());
    updateMaxLength();
    emit highlightsChanged();
}

void TextMarks::setHighlights(const std::vector<TextHighlight> &highlights)
{
    m_highlights.clear();
    for (int style = 0; style < kStyles; ++style) {
        std::vector<std::pair<qint64, qint64>> ranges;
        for (const TextHighlight &h : highlights) {
            if (h.style == style)
                ranges.emplace_back(h.start, h.end);
        }
        for (const auto &[start, end] : ranges) {
            const qint64 s = std::clamp<qint64>(start, 0, m_document->size());
            const qint64 e = std::clamp<qint64>(end, 0, m_document->size());
            if (e > s)
                insertHighlight({s, e, style});
        }
    }
    updateMaxLength();
    emit highlightsChanged();
}

std::vector<TextHighlight> TextMarks::highlightsIn(qint64 start, qint64 end) const
{
    std::vector<TextHighlight> found;
    if (m_highlights.empty())
        return found;
    // Every overlapping range starts after start - (longest range).
    const auto first = std::lower_bound(m_highlights.begin(), m_highlights.end(), start - m_maxLength,
                                        [](const TextHighlight &h, qint64 value) { return h.start < value; });
    for (auto it = first; it != m_highlights.end() && it->start < end; ++it) {
        if (it->end > start)
            found.push_back(*it);
    }
    return found;
}

qint64 TextMarks::nextHighlight(qint64 offset, bool forward) const
{
    if (m_highlights.empty())
        return -1;
    if (forward) {
        const auto it = std::upper_bound(m_highlights.begin(), m_highlights.end(), offset,
                                         [](qint64 value, const TextHighlight &h) { return value < h.start; });
        return it != m_highlights.end() ? it->start : m_highlights.front().start;
    }
    const auto it = std::lower_bound(m_highlights.begin(), m_highlights.end(), offset,
                                     [](const TextHighlight &h, qint64 value) { return h.start < value; });
    return it != m_highlights.begin() ? (it - 1)->start : m_highlights.back().start;
}

void TextMarks::updateMaxLength()
{
    m_maxLength = 0;
    for (const TextHighlight &h : m_highlights)
        m_maxLength = std::max(m_maxLength, h.end - h.start);
}

// ---------------------------------------------------------------- following edits

void TextMarks::edited(qint64 position, qint64 removed, qint64 inserted, qint64 lineDelta)
{
    const qint64 removedEnd = position + removed;
    const qint64 delta = inserted - removed;

    if (!m_bookmarks.empty()) {
        std::vector<qint64> touched; // bookmarks whose line may have changed its start
        std::vector<qint64> moved;
        bool changed = false;
        for (const qint64 bookmark : m_bookmarks) {
            if (bookmark < position) {
                moved.push_back(bookmark);
            } else if (bookmark == position && removed == 0 && lineDelta <= 0) {
                moved.push_back(bookmark); // typing at the start of the line
            } else if (bookmark == position && removed == 0) {
                // A line break inserted at the start of the line: the bookmark stays with its text.
                touched.push_back(position + inserted);
                changed = true;
            } else if (bookmark > removedEnd) {
                moved.push_back(bookmark + delta);
                changed = changed || delta != 0;
            } else { // its start (or the line break before it) was replaced
                touched.push_back(bookmark > position ? position + inserted : position);
                changed = true;
            }
        }
        if (changed) {
            normalizeBookmarks(touched);
            moved.insert(moved.end(), touched.begin(), touched.end());
            std::sort(moved.begin(), moved.end());
            moved.erase(std::unique(moved.begin(), moved.end()), moved.end());
            m_bookmarks = std::move(moved);
            emit bookmarksChanged();
        }
    }

    if (shiftAnnotations(m_notes, position, removed, inserted))
        emit notesMoved();
    if (shiftAnnotations(m_markers, position, removed, inserted))
        emit markersMoved();

    if (!m_highlights.empty()) {
        bool changed = false;
        std::vector<TextHighlight> result;
        result.reserve(m_highlights.size());
        for (TextHighlight h : m_highlights) {
            if (h.end <= position) {
                result.push_back(h);
                continue;
            }
            if (h.start >= removedEnd) { // after the edit (text inserted right before it stays outside)
                h.start += delta;
                h.end += delta;
                changed = changed || delta != 0;
                result.push_back(h);
                continue;
            }
            // Overlaps the edit: removed bytes leave it, inserted ones inside it join it.
            const qint64 start = h.start < position ? h.start : position + inserted;
            const qint64 end = h.end > removedEnd ? h.end + delta : (h.start < position ? position : position + inserted);
            changed = true;
            if (end > start)
                result.push_back({start, end, h.style});
        }
        if (changed) {
            std::stable_sort(result.begin(), result.end(),
                             [](const TextHighlight &a, const TextHighlight &b) { return a.start < b.start; });
            m_highlights = std::move(result);
            updateMaxLength();
            emit highlightsChanged();
        }
    }
}

// ---------------------------------------------------------------- notes and markers

namespace {

const TextNote *findAnnotation(const std::vector<TextNote> &list, const QString &id)
{
    for (const TextNote &item : list)
        if (item.id == id)
            return &item;
    return nullptr;
}

TextNote *findAnnotation(std::vector<TextNote> &list, const QString &id)
{
    return const_cast<TextNote *>(findAnnotation(std::as_const(list), id));
}

QString addAnnotation(std::vector<TextNote> &list, TextNote item, qint64 size)
{
    if (item.id.isEmpty())
        item.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    item.start = std::clamp<qint64>(item.start, 0, size);
    item.end = std::clamp<qint64>(item.end, item.start, size);
    if (!item.created.isValid())
        item.created = QDateTime::currentDateTimeUtc();
    if (!item.modified.isValid())
        item.modified = item.created;
    const QString id = item.id;
    list.push_back(std::move(item));
    sortNotes(list);
    return id;
}

bool removeAnnotation(std::vector<TextNote> &list, const QString &id)
{
    const auto it = std::find_if(list.begin(), list.end(), [&](const TextNote &item) { return item.id == id; });
    if (it == list.end())
        return false;
    list.erase(it);
    return true;
}

void clampAnnotations(std::vector<TextNote> &list, qint64 size)
{
    for (TextNote &item : list) {
        item.start = std::clamp<qint64>(item.start, 0, size);
        item.end = std::clamp<qint64>(item.end, item.start, size);
    }
    sortNotes(list);
}

std::vector<const TextNote *> annotationsIn(const std::vector<TextNote> &list, qint64 start, qint64 end)
{
    std::vector<const TextNote *> result;
    for (const TextNote &item : list) {
        if (item.start > end || (item.start == end && end > start))
            break;
        if (item.end > start || item.start >= start)
            result.push_back(&item);
    }
    return result;
}

qint64 nextAnnotation(const std::vector<TextNote> &list, qint64 offset, bool forward)
{
    if (list.empty())
        return -1;
    if (forward) {
        for (const TextNote &item : list)
            if (item.start > offset)
                return item.start;
        return list.front().start;
    }
    for (auto it = list.rbegin(); it != list.rend(); ++it)
        if (it->start < offset)
            return it->start;
    return list.back().start;
}

// Reloaded or restored: what lies beyond the end moves to the end.
bool clampToSize(std::vector<TextNote> &list, qint64 size)
{
    bool moved = false;
    for (TextNote &item : list) {
        const qint64 start = std::min(item.start, size);
        const qint64 end = std::min(item.end, size);
        if (start != item.start || end != item.end) {
            item.start = start;
            item.end = end;
            moved = true;
        }
    }
    return moved;
}

} // namespace

bool TextMarks::shiftAnnotations(std::vector<TextNote> &list, qint64 position, qint64 removed, qint64 inserted)
{
    if (list.empty())
        return false;
    const qint64 removedEnd = position + removed;
    const qint64 delta = inserted - removed;
    bool moved = false;
    for (TextNote &item : list) {
        const bool point = item.start == item.end;
        const auto shift = [&](qint64 offset, bool isEnd) {
            if (offset < position)
                return offset;
            if (offset > removedEnd)
                return offset + delta;
            if (removed == 0) // typed at the offset: it stays with the text after it, a range's end before it
                return isEnd && !point ? offset : offset + delta;
            if (isEnd)
                return position + inserted;
            return offset == removedEnd ? position + inserted : position; // its start removed: the new text joins
        };
        const qint64 start = shift(item.start, false);
        const qint64 end = point ? start : std::max(start, shift(item.end, true));
        if (start != item.start || end != item.end) {
            item.start = start;
            item.end = end;
            moved = true;
        }
    }
    if (moved)
        sortNotes(list);
    return moved;
}

const TextNote *TextMarks::note(const QString &id) const
{
    return findAnnotation(m_notes, id);
}

QString TextMarks::addNote(TextNote note)
{
    const QString id = addAnnotation(m_notes, std::move(note), m_document->size());
    emit notesChanged(true);
    return id;
}

bool TextMarks::setNoteText(const QString &id, const QString &text)
{
    TextNote *note = findAnnotation(m_notes, id);
    if (!note)
        return false;
    if (note->text != text) {
        note->text = text;
        note->modified = QDateTime::currentDateTimeUtc();
        emit notesChanged(true);
    }
    return true;
}

bool TextMarks::removeNote(const QString &id)
{
    if (!removeAnnotation(m_notes, id))
        return false;
    emit notesChanged(true);
    return true;
}

void TextMarks::clearNotes()
{
    if (m_notes.empty())
        return;
    m_notes.clear();
    emit notesChanged(true);
}

void TextMarks::setNotes(std::vector<TextNote> notes)
{
    clampAnnotations(notes, m_document->size());
    m_notes = std::move(notes);
    emit notesChanged(false);
}

std::vector<const TextNote *> TextMarks::notesIn(qint64 start, qint64 end) const
{
    return annotationsIn(m_notes, start, end);
}

qint64 TextMarks::nextNote(qint64 offset, bool forward) const
{
    return nextAnnotation(m_notes, offset, forward);
}

const TextNote *TextMarks::marker(const QString &id) const
{
    return findAnnotation(m_markers, id);
}

QString TextMarks::addMarker(TextNote marker)
{
    const QString id = addAnnotation(m_markers, std::move(marker), m_document->size());
    emit markersChanged(true);
    return id;
}

bool TextMarks::setMarkerColor(const QString &id, quint32 argb)
{
    TextNote *marker = findAnnotation(m_markers, id);
    if (!marker)
        return false;
    if (marker->color != argb) {
        marker->color = argb;
        marker->modified = QDateTime::currentDateTimeUtc();
        emit markersChanged(true);
    }
    return true;
}

bool TextMarks::removeMarker(const QString &id)
{
    if (!removeAnnotation(m_markers, id))
        return false;
    emit markersChanged(true);
    return true;
}

int TextMarks::removeMarkersIn(qint64 start, qint64 end)
{
    const auto size = m_markers.size();
    std::erase_if(m_markers, [&](const TextNote &m) {
        return start == end ? m.start <= start && (start < m.end || m.start == start) : m.start < end && m.end > start;
    });
    const int removed = int(size - m_markers.size());
    if (removed > 0)
        emit markersChanged(true);
    return removed;
}

void TextMarks::clearMarkers()
{
    if (m_markers.empty())
        return;
    m_markers.clear();
    emit markersChanged(true);
}

void TextMarks::setMarkers(std::vector<TextNote> markers)
{
    clampAnnotations(markers, m_document->size());
    m_markers = std::move(markers);
    emit markersChanged(false);
}

std::vector<const TextNote *> TextMarks::markersIn(qint64 start, qint64 end) const
{
    return annotationsIn(m_markers, start, end);
}

qint64 TextMarks::nextMarker(qint64 offset, bool forward) const
{
    return nextAnnotation(m_markers, offset, forward);
}

void TextMarks::documentReset()
{
    // Reloaded or restored: keep what still lies inside the text.
    const qint64 size = m_document->size();
    std::vector<qint64> bookmarks;
    for (const qint64 bookmark : m_bookmarks) {
        if (bookmark <= size)
            bookmarks.push_back(bookmark);
    }
    normalizeBookmarks(bookmarks);
    if (bookmarks != m_bookmarks) {
        m_bookmarks = std::move(bookmarks);
        emit bookmarksChanged();
    }
    if (clampToSize(m_notes, size))
        emit notesMoved();
    if (clampToSize(m_markers, size))
        emit markersMoved();
    std::vector<TextHighlight> highlights;
    for (TextHighlight h : m_highlights) {
        h.end = std::min(h.end, size);
        if (h.end > h.start)
            highlights.push_back(h);
    }
    if (highlights != m_highlights) {
        m_highlights = std::move(highlights);
        updateMaxLength();
        emit highlightsChanged();
    }
}

void TextMarks::setNotesStatus(const QString &text, bool warning)
{
    if (text == m_notesStatus && warning == m_notesStatusWarning)
        return;
    m_notesStatus = text;
    m_notesStatusWarning = warning;
    emit notesStatusChanged();
}

} // namespace wplus
