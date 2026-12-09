#pragma once

#include "core/wplus_core_export.h"

#include <QDateTime>
#include <QObject>
#include <QString>

#include <vector>

namespace wplus {

class Document;

// A highlighted range (Edit → Highlight): [start, end) in one of the highlight colors.
struct TextHighlight
{
    qint64 start = 0;
    qint64 end = 0;
    int style = 0; // 0 .. TextMarks::kStyles - 1
    bool operator==(const TextHighlight &) const = default;
};

// A note at a place of the document, like a comment in Word: [start, end) (start == end:
// a point), its text, who wrote it and when. Follows edits like a highlight, but is never dropped:
// a removed range shrinks to a point.
struct TextNote
{
    // Where a note loaded from a notes file was found in the current text.
    enum class Place : quint8 {
        Kept,  // at its old place, the text there unchanged
        Found, // the file changed: found again by its text
        Lost,  // not found: shown at its old line and column
    };
    QString id;
    qint64 start = 0;
    qint64 end = 0;
    QString text;
    quint32 color = 0; // markers: the background as ARGB; notes: unused
    QString author;
    QDateTime created;
    QDateTime modified;
    Place place = Place::Kept;
    int source = -1; // the notes file it came from (the window's numbering), -1: new
    bool operator==(const TextNote &) const = default;
};

// Bookmarks and highlights of a document. Both are byte offsets that follow
// every edit, so they work in huge files whose line numbers are not known yet:
// a bookmark is the start offset of its line, a highlight a range of bytes.
// Owned by the Document (Document::marks()), shared by all views of it.
class WPLUS_CORE_EXPORT TextMarks : public QObject
{
    Q_OBJECT

public:
    static constexpr int kStyles = 5;

    explicit TextMarks(Document *document);

    // --- bookmarks: line start offsets, sorted
    const std::vector<qint64> &bookmarks() const { return m_bookmarks; }
    bool hasBookmark(qint64 lineStart) const;
    // Sets or removes the bookmark of the line that contains `offset`; returns the new state.
    bool toggleBookmark(qint64 offset);
    void setBookmark(qint64 offset, bool on);
    // Bookmarks the lines that contain these offsets (e.g. all search hits).
    void addBookmarks(const std::vector<qint64> &offsets);
    // Replaces all bookmarks (session restore); offsets are moved to their line starts.
    void setBookmarks(const std::vector<qint64> &offsets);
    void clearBookmarks();
    // The next bookmarked line after the line of `offset` (or before it), wrapping around
    // the document. -1 if there is none.
    qint64 nextBookmark(qint64 offset, bool forward) const;
    // The bookmarked lines as [start, next line start) ranges, in order.
    std::vector<std::pair<qint64, qint64>> bookmarkedLines() const;

    // --- highlights: sorted by start; ranges of one style never overlap
    const std::vector<TextHighlight> &highlights() const { return m_highlights; }
    // Adds a range; it merges with touching ranges of the same style.
    void addHighlight(qint64 start, qint64 end, int style);
    void addHighlights(const std::vector<std::pair<qint64, qint64>> &ranges, int style);
    // Removes the highlights of one style (-1: all).
    void removeHighlights(int style = -1);
    void setHighlights(const std::vector<TextHighlight> &highlights);
    // Highlights that overlap [start, end).
    std::vector<TextHighlight> highlightsIn(qint64 start, qint64 end) const;
    // Start of the next highlight after `offset` (or the last one before it), wrapping. -1: none.
    qint64 nextHighlight(qint64 offset, bool forward) const;

    // --- notes: sorted by start
    const std::vector<TextNote> &notes() const { return m_notes; }
    const TextNote *note(const QString &id) const;
    // Adds a note (an empty id gets a new one); returns its id.
    QString addNote(TextNote note);
    // A note's text changed (also its modification time); false when there is no such note.
    bool setNoteText(const QString &id, const QString &text);
    bool removeNote(const QString &id);
    void clearNotes();
    // Replaces all notes (loaded from notes files); emits notesChanged(false).
    void setNotes(std::vector<TextNote> notes);
    // Notes whose range touches [start, end) (a point note at `start` counts).
    std::vector<const TextNote *> notesIn(qint64 start, qint64 end) const;
    // The start of the next note after `offset` (or the last before it), wrapping. -1: none.
    qint64 nextNote(qint64 offset, bool forward) const;
    // A line about the notes as a whole, shown above them (e.g. whether the file changed since
    // they were written); `warning` shows it as one.
    void setNotesStatus(const QString &text, bool warning);
    QString notesStatus() const { return m_notesStatus; }
    bool notesStatusIsWarning() const { return m_notesStatusWarning; }

    // --- markers: text marked with any background color, kept outside the file like
    // notes (a marker is a TextNote with a color and no text); sorted by start.
    const std::vector<TextNote> &markers() const { return m_markers; }
    const TextNote *marker(const QString &id) const;
    QString addMarker(TextNote marker); // an empty id gets a new one; returns its id
    bool setMarkerColor(const QString &id, quint32 argb);
    bool removeMarker(const QString &id);
    // Removes the markers that overlap [start, end) (a point at `start` counts); returns how many.
    int removeMarkersIn(qint64 start, qint64 end);
    void clearMarkers();
    void setMarkers(std::vector<TextNote> markers); // emits markersChanged(false)
    std::vector<const TextNote *> markersIn(qint64 start, qint64 end) const;
    qint64 nextMarker(qint64 offset, bool forward) const;

    // Offset of the start of the line containing `offset`, and of the line after it.
    qint64 lineStartOf(qint64 offset) const;
    qint64 nextLineStart(qint64 offset) const;

signals:
    void bookmarksChanged();
    void highlightsChanged();
    // Notes added, changed or removed; `byUser` is false when they were loaded or replaced as a whole.
    void notesChanged(bool byUser);
    void notesStatusChanged();
    void notesMoved(); // an edit moved them (nothing to save until the document is saved)
    void markersChanged(bool byUser);
    void markersMoved();

private:
    void edited(qint64 position, qint64 removed, qint64 inserted, qint64 lineDelta);
    void documentReset();
    void normalizeBookmarks(std::vector<qint64> &bookmarks) const;
    void insertHighlight(TextHighlight highlight); // merges, keeps the order
    void updateMaxLength();
    // Notes and markers follow an edit; true when any moved.
    static bool shiftAnnotations(std::vector<TextNote> &list, qint64 position, qint64 removed, qint64 inserted);

    Document *m_document;
    std::vector<qint64> m_bookmarks;
    std::vector<TextHighlight> m_highlights;
    std::vector<TextNote> m_notes;
    std::vector<TextNote> m_markers;
    QString m_notesStatus;
    bool m_notesStatusWarning = false;
    qint64 m_maxLength = 0; // longest highlight, to find the ones overlapping a range
};

} // namespace wplus
