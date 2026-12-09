#pragma once

#include "core/TextMarks.h"
#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QDateTime>
#include <QString>

#include <atomic>
#include <vector>

namespace wplus {

class Document;

// What an annotations file holds: notes (".notes.wplus") or markers (".marker.wplus",
// colored ranges without text). Both have the same shape.
enum class AnnotationKind : quint8 { Notes, Markers };

// Notes files: ".notes.wplus" beside documents (or above them) and the user's notes
// folder. One file holds the notes of several documents; each document's entry keeps its size,
// time and SHA-256, so a changed file is noticed. A note keeps its place three ways: the offset,
// line and column, and the text it marks with some text before and after it, by which it is
// found again in a changed file (`locateNote`).

// What a note remembers of its place.
struct NoteAnchor
{
    qint64 offset = -1;
    qint64 length = 0;
    qint64 line = 0;   // from 1 (0: unknown)
    qint64 column = 0; // from 1, a character (grapheme cluster) like the status bar's "Col"
    QByteArray selected; // the marked bytes (at most kNoteSelectedMax of them)
    QByteArray before;   // up to kNoteContext bytes before it
    QByteArray after;    // and after it
    bool operator==(const NoteAnchor &) const = default;
};

inline constexpr qsizetype kNoteContext = 40;
inline constexpr qsizetype kNoteSelectedMax = 4096;

struct NoteRecord
{
    QString id;
    QString text;
    quint32 color = 0; // markers: ARGB
    QString author;
    QDateTime created;
    QDateTime modified;
    NoteAnchor anchor;
    bool operator==(const NoteRecord &) const = default;
};

struct NotedFile
{
    QString path; // relative to the notes file's folder with '/', or absolute in the user's folder
    qint64 size = -1;
    QDateTime fileModified;
    QString sha256; // hex; empty when not known
    std::vector<NoteRecord> notes;
    bool operator==(const NotedFile &) const = default;
};

struct WPLUS_CORE_EXPORT NotesFile
{
    AnnotationKind kind = AnnotationKind::Notes;
    std::vector<NotedFile> files;

    // A missing file reads as empty (true); false with *error for a broken one or one of another kind.
    static bool read(const QString &path, NotesFile *out, QString *error = nullptr,
                     AnnotationKind kind = AnnotationKind::Notes);
    bool write(const QString &path, QString *error = nullptr) const; // through a temporary file
    QByteArray toJson() const;
    static bool fromJson(const QByteArray &json, NotesFile *out, QString *error = nullptr,
                         AnnotationKind kind = AnnotationKind::Notes);

    NotedFile *find(const QString &key);
    const NotedFile *find(const QString &key) const;
    // Replaces the entry of `key` (removes it when `entry` has no notes).
    void put(const QString &key, NotedFile entry);
};

// The name of a local notes file.
WPLUS_CORE_EXPORT QString localNotesFileName(AnnotationKind kind = AnnotationKind::Notes); // ".notes.wplus", ".marker.wplus"
// How a document is named in a notes file: relative to a local notes file's folder (with '/'),
// absolute in the user's notes folder (`notesFile` empty).
WPLUS_CORE_EXPORT QString notesKey(const QString &notesFile, const QString &documentPath);
// The user's notes file of a document: one file per document, named after its path.
WPLUS_CORE_EXPORT QString userNotesFile(const QString &notesFolder, const QString &documentPath,
                                        AnnotationKind kind = AnnotationKind::Notes);

// The anchor of [start, end) in the document's current text.
WPLUS_CORE_EXPORT NoteAnchor anchorOf(const Document &document, qint64 start, qint64 end);
// Finds an anchor in the document's current text: at its old place, else by its text (the marked
// text with the most matching context, the nearest one of equals), else at its line and column.
WPLUS_CORE_EXPORT TextNote::Place locateNote(const Document &document, const NoteAnchor &anchor, qint64 *start,
                                             qint64 *end);

// SHA-256 of a file in hex (empty when it cannot be read); for worker threads.
WPLUS_CORE_EXPORT QString fileSha256(const QString &path, const std::atomic_bool *cancel = nullptr);

// "login (computer)", or just the login.
WPLUS_CORE_EXPORT QString defaultNoteAuthor();

} // namespace wplus
