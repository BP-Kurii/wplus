#pragma once

#include "core/wplus_core_export.h"

#include "ChangeTracker.h"
#include "Encoding.h"
#include "LineIndex.h"
#include "PieceTable.h"

#include <QDateTime>
#include <QObject>
#include <QString>

#include <functional>
#include <limits>
#include <optional>
#include <thread>
#include <vector>

namespace wplus { class TextMarks; }

namespace wplus {

struct DocumentLoadOptions
{
    bool detectEncoding = true;          // otherwise UTF-8 unless the file has a BOM
    std::optional<TextEncoding> encoding; // force an encoding (e.g. "reopen as ...")
};

// A text document backed by a file.
//
// Small files are indexed while loading. Larger files show their first lines
// immediately and are indexed on a worker thread. The document is read-only
// until indexing has finished. All bytes are preserved: what is not changed
// is written back exactly as it was read.
//
// Encodings: UTF-8 and single-byte code pages are kept as they are
// on disk (a BOM is hidden from the text and written back on save). UTF-16 and
// UTF-32 files are converted to UTF-8 in memory and converted back on save.
class WPLUS_CORE_EXPORT Document : public QObject
{
    Q_OBJECT

public:
    // CR (classic Mac) lives as LF in memory, like UTF-16 lives as UTF-8: lines, search
    // and the editor only know '\n'; loading converts CR to LF and saving converts back.
    enum class LineEnding { LF, CRLF, CR };

    using LoadOptions = DocumentLoadOptions;

    static constexpr qint64 kSynchronousIndexLimit = 8 * 1024 * 1024;
    static constexpr qint64 kMaxConvertedSize = 256 * 1024 * 1024; // UTF-16/32 and conversions
    // Files up to this size are copied into memory when loaded, so later changes
    // to the file by other programs cannot alter the document.
    static constexpr qint64 kInMemoryLimit = kSynchronousIndexLimit;

    explicit Document(QObject *parent = nullptr);
    ~Document() override;

    bool load(const QString &path, QString *error = nullptr, const LoadOptions &options = {});
    // Called while saving with the bytes written so far and the total (e.g. for a progress bar).
    using SaveProgress = std::function<void(qint64 written, qint64 total)>;
    bool save(QString *error = nullptr, const SaveProgress &progress = {});
    bool saveAs(const QString &path, QString *error = nullptr, const SaveProgress &progress = {});
    // Renames the document's file on disk (unsaved changes stay unsaved) and follows it.
    bool renameFile(const QString &newPath, QString *error = nullptr);
    // Restores unsaved text from a backup (session restore, crash recovery): `content`
    // holds the document's bytes (UTF-8 for UTF-16/32 documents). The document gets
    // `filePath` (may be empty) and counts as modified; there is nothing to undo.
    void restoreUnsaved(const QString &filePath, const QByteArray &content, TextEncoding encoding,
                        LineEnding lineEnding);
    // --- the file on disk (changes by other programs)
    enum class DiskChange { None, Appended, Changed, Removed };
    // Compares the file with its state at the last load, save or reload. Appended
    // means it grew and the end of the old content is unchanged (e.g. a log file).
    // `exact` (follow mode) asks the open file for its size and compares the end of the
    // old content instead of the time stamp: Windows updates both in the directory only late
    // while another program keeps writing to the file.
    DiskChange diskChange(bool exact = false) const;
    // Loads only the appended part (DiskChange::Appended, unmodified document), at most
    // `maxBytes` of it; the rest is appended by the next call.
    bool appendFromDisk(QString *error = nullptr, qint64 maxBytes = std::numeric_limits<qint64>::max());
    // Loads the file again in the current encoding. Drops unsaved changes and the undo history.
    bool reload(QString *error = nullptr);
    // Keeps this version although the file changed or vanished: the current state of
    // the file counts as known, and the document counts as modified.
    void keepDespiteDiskChange();

    // A problem found while loading that did not stop it (e.g. invalid UTF-16), or empty.
    QString loadWarning() const { return m_loadWarning; }

    QString filePath() const { return m_path; }
    QString displayName() const;
    void setUntitledName(const QString &name) { m_untitledName = name; }
    // Treats the current text as unchanged (e.g. a generated document such as an API
    // response): closing it does not ask, the change bar starts empty.
    void markUnmodified();

    qint64 size() const { return m_text.size(); }
    QByteArray read(qint64 position, qint64 length) const { return m_text.read(position, length); }

    qint64 lineCount() const { return m_index.lineCount(); }
    std::vector<qint64> lineStarts(qint64 firstLine, qint64 count) const;
    qint64 lineStart(qint64 line) const;
    // -1 while indexing for offsets whose line number is not known yet (see indexedEnd()).
    qint64 lineOfOffset(qint64 offset) const { return m_index.lineOf(m_text, offset); }
    // Offsets up to here have known line numbers (the whole document once indexing is done).
    qint64 indexedEnd() const { return m_index.isComplete() ? size() : m_index.scannedEnd(); }
    ChangeTracker::State lineState(qint64 line) const { return m_changes.stateAt(line); }

    LineEnding lineEnding() const { return m_lineEnding; }
    // Line ending used for new line breaks; existing text is not converted.
    void setLineEnding(LineEnding ending) { m_lineEnding = ending; }
    static LineEnding platformLineEnding();
    // The bytes of a new line break in memory ("\n" also for CR).
    QByteArray lineEndingBytes() const;
    // The text has both CR LF and LF line breaks (documents up to kInMemoryLimit; larger ones
    // report false). Edits that bring in the other kind set it; conversions clear it.
    bool hasMixedLineEndings() const { return m_mixedLineEndings; }

    // --- encoding
    TextEncoding encoding() const { return m_encoding; }
    // The encoding of the bytes in the document (UTF-8 for UTF-16/32 documents).
    Encoding textEncoding() const { return internalEncoding(m_encoding.encoding); }
    // Encodes typed or pasted text for this document.
    QByteArray encodeText(const QString &text, int *unrepresentable = nullptr) const;
    // For a new, empty document: the encoding it will be saved in (no undo step).
    void setInitialEncoding(TextEncoding encoding);
    // Shows the same bytes in another byte-compatible encoding ("interpret as").
    // Only a change of the BOM alters the saved file; that is an undoable edit.
    bool reinterpret(TextEncoding encoding);
    // Converts the text to `encoding` ("convert to"): one undoable step that also
    // restores the encoding. Characters `encoding` cannot represent become '?'.
    bool convertTo(TextEncoding encoding, QString *error = nullptr, int *unrepresentable = nullptr);
    // Converts every line break (CR LF and LF) to `ending` and uses it for new ones: one undoable
    // step that also restores the line ending. Choosing the current ending makes a
    // file with mixed endings uniform. A lone CR is left as it is.
    bool convertLineEndings(LineEnding ending, QString *error = nullptr);
    // Characters the text has that `encoding` cannot represent.
    int unrepresentableIn(TextEncoding encoding) const;

    bool isIndexing() const { return m_indexing; }
    // Read-only while indexing, write-protected by the user (or because the file is large),
    // or shown in the reading view. Changes by other programs are still loaded.
    bool isReadOnly() const { return m_indexing || m_writeProtected || m_reading; }
    bool isWriteProtected() const { return m_writeProtected; }
    void setWriteProtected(bool on);
    // The reading view: nothing can be typed, but deliberate changes of the view (a checkbox
    // clicked) still go through a ReadingEdit.
    bool isReading() const { return m_reading; }
    void setReading(bool on);
    class ReadingEdit
    {
    public:
        explicit ReadingEdit(Document *document)
            : m_document(document), m_was(document->m_reading)
        {
            document->m_reading = false;
        }
        ~ReadingEdit() { m_document->m_reading = m_was; }
        ReadingEdit(const ReadingEdit &) = delete;
        ReadingEdit &operator=(const ReadingEdit &) = delete;

    private:
        Document *m_document;
        bool m_was;
    };
    bool isModified() const { return m_undoIndex != m_cleanIndex; }
    // The text counts as unsaved again (a copy of a file on a server that could not be uploaded);
    // no undo step leads back to the saved state.
    void markUnsaved();

    void insert(qint64 position, const QByteArray &bytes) { replace(position, 0, bytes); }
    void remove(qint64 position, qint64 length) { replace(position, length, {}); }
    void replace(qint64 position, qint64 length, const QByteArray &bytes);
    // Replaces [position, position + old.size()), which holds `old`, by `bytes`, but only the part
    // that differs: the change bar, bookmarks and highlights around it stay.
    void replaceChanged(qint64 position, const QByteArray &old, const QByteArray &bytes);
    // The next edit starts a new undo step instead of being merged into the last one.
    void breakUndoGroup() { m_mergeAllowed = false; }
    // All edits between begin and end become one undo step (e.g. "Replace All"). Calls nest.
    void beginCompoundEdit();
    void endCompoundEdit();

    // A consistent copy of the text that can be read on another thread while
    // this document keeps changing (cheap: the original file and the add buffer are shared).
    PieceTable snapshot() const { return m_text; }

    // Bookmarks and highlights; they follow the edits of this document.
    TextMarks *marks() const { return m_marks; }

    bool canUndo() const { return !isReadOnly() && m_undoIndex > 0; }
    bool canRedo() const { return !isReadOnly() && m_undoIndex < qint64(m_undo.size()); }
    // Both return the caret position after the change, or -1 if nothing happened.
    qint64 undo();
    qint64 redo();

signals:
    void contentsChanged();
    void lineCountChanged(qint64 lineCount);
    void modificationChanged(bool modified);
    void undoAvailabilityChanged();
    void filePathChanged(const QString &path);
    void encodingChanged();
    void indexingProgress(int percent);
    void indexingFinished();
    void writeProtectionChanged(bool on);
    // An edit replaced lines [firstLine, firstLine + removedLines] by
    // [firstLine, firstLine + insertedLines] (counts of line breaks).
    void linesEdited(qint64 firstLine, qint64 removedLines, qint64 insertedLines);
    // The same edit in bytes: [position, position + removedLength) became insertedLength
    // bytes; lineDelta = inserted minus removed line breaks (e.g. to move search results).
    void textEdited(qint64 position, qint64 removedLength, qint64 insertedLength, qint64 lineDelta);
    // The whole text was replaced (load, reload, restore): line-based state is void.
    void reset();

private:
    struct EditStep
    {
        qint64 position = 0;
        Pieces removed;
        qint64 removedLength = 0;
        Pieces inserted;
        qint64 insertedLength = 0;
    };
    struct UndoEntry
    {
        std::vector<EditStep> steps;
        std::optional<TextEncoding> encodingBefore; // set when the entry changes the encoding
        std::optional<TextEncoding> encodingAfter;
        std::optional<LineEnding> lineEndingBefore; // set when the entry changes the line ending
        std::optional<LineEnding> lineEndingAfter;
    };

    Pieces applyChange(qint64 position, qint64 removeLength, const Pieces &insertPieces);
    qint64 countNewlines(qint64 position, qint64 length) const;
    void truncateRedo();
    void pushUndo(EditStep step);
    UndoEntry &propertyEntry(); // the undo entry a change of a document property goes into
    void recordEncodingChange(TextEncoding before, TextEncoding after);
    void setEncoding(TextEncoding encoding);
    static bool canMerge(const EditStep &previous, const EditStep &next);
    void materializeUndoHistory();
    void updateModified();
    void rebuildIndexFromText();
    void startIndexing(const QString &path, qint64 skip, qint64 fileSize);
    void stopIndexing();
    void recordDiskState(qint64 knownSize = -1);

    PieceTable m_text;
    LineIndex m_index;
    ChangeTracker m_changes;

    std::vector<UndoEntry> m_undo;
    qint64 m_undoIndex = 0;  // number of applied entries
    qint64 m_cleanIndex = 0; // m_undoIndex at the last save/load, -1 if unreachable
    bool m_mergeAllowed = false;
    int m_compoundDepth = 0;
    bool m_compoundEntryOpen = false; // the current compound edit already has an undo entry
    bool m_wasModified = false;

    QString m_path;
    QString m_untitledName;
    QString m_loadWarning;
    // The file as it was at the last load or save, to notice changes by other programs.
    qint64 m_diskSize = -1; // -1: no file
    QDateTime m_diskModified;
    QByteArray m_diskTail; // its last bytes, to tell an append from other changes
    LineEnding m_lineEnding;
    bool m_mixedLineEndings = false;
    void updateMixedLineEndings(); // scans the text (in-memory sizes only)
    void noteInsertedLineEndings(const QByteArray &bytes);
    TextEncoding m_encoding;

    bool m_indexing = false;
    bool m_writeProtected = false; // kept when the file is loaded again
    bool m_reading = false;        // shown in the reading view
    TextMarks *m_marks = nullptr;
    quint64 m_indexGeneration = 0;
    std::jthread m_indexThread;
};

} // namespace wplus
