#include "Document.h"
#include "TextMarks.h"

#include "LineDecoder.h"
#include "SaveFile.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QThread>

#include <algorithm>
#include <memory>

namespace wplus {

namespace {

constexpr qint64 kIoChunk = 4 * 1024 * 1024;
// Saving tries again when another program briefly holds the file: kSaveAttempts/kSaveRetryDelayMs in SaveFile.h.
constexpr qint64 kDiskTailSize = 4096;
constexpr qint64 kLineEndingScanLimit = 16 * 1024 * 1024; // first line break searched this far

} // namespace

Document::LineEnding Document::platformLineEnding()
{
#ifdef Q_OS_WIN
    return LineEnding::CRLF;
#else
    return LineEnding::LF;
#endif
}

Document::Document(QObject *parent)
    : QObject(parent)
    , m_untitledName(tr("new"))
    , m_lineEnding(platformLineEnding())
    , m_marks(new TextMarks(this))
{
}

Document::~Document()
{
    stopIndexing();
}

QString Document::displayName() const
{
    return m_path.isEmpty() ? m_untitledName : QFileInfo(m_path).fileName();
}

QByteArray Document::lineEndingBytes() const
{
    return m_lineEnding == LineEnding::CRLF ? QByteArrayLiteral("\r\n") : QByteArrayLiteral("\n");
}

std::vector<qint64> Document::lineStarts(qint64 firstLine, qint64 count) const
{
    return m_index.lineStarts(m_text, firstLine, count);
}

qint64 Document::lineStart(qint64 line) const
{
    const auto starts = lineStarts(line, 1);
    return starts.empty() ? size() : starts.front();
}

// ---------------------------------------------------------------- loading

bool Document::load(const QString &path, QString *error, const LoadOptions &options)
{
    auto source = FileSource::open(path, error);
    if (!source)
        return false;

    // Choose the encoding.
    const QByteArray head = source->read(0, 64 * 1024);
    const TextEncoding detected = detectEncoding(head, head.size() == source->size(), path);
    TextEncoding encoding = options.encoding ? *options.encoding
                            : options.detectEncoding ? detected
                            : detected.bom           ? detected
                                                     : TextEncoding{};
    const QByteArray bom = bomBytes(encoding);
    const qint64 skip = !bom.isEmpty() && head.startsWith(bom) ? bom.size() : 0;

    // UTF-16/32 is converted into memory: check the size before changing anything.
    PieceTable text;
    QString warning;
    if (isByteCompatible(encoding.encoding)) {
        text = PieceTable(source, skip);
        if (source->size() <= kInMemoryLimit)
            text.detachFromOriginal(); // the file handle is closed again right away
    } else {
        if (source->size() > kMaxConvertedSize) {
            if (error)
                *error = tr("Files in %1 larger than %2 MB cannot be opened.")
                             .arg(encodingName(encoding))
                             .arg(kMaxConvertedSize / (1024 * 1024));
            return false;
        }
        QByteArray lossy;
        const auto utf8 = convertToUtf8(source->read(skip, source->size() - skip), encoding.encoding, &lossy);
        if (!utf8)
            warning = tr("The file contains bytes that are not valid %1. They were replaced by the replacement character (U+FFFD), which will also be saved.")
                          .arg(encodingName(encoding));
        text = PieceTable::fromBytes(utf8.value_or(lossy));
    }

    stopIndexing();
    m_text = std::move(text);
    m_encoding = encoding;
    m_loadWarning = warning;
    m_changes.clear();
    m_undo.clear();
    m_undoIndex = 0;
    m_cleanIndex = 0;
    m_mergeAllowed = false;
    m_path = QFileInfo(path).absoluteFilePath();

    // The line ending of the first line break, also after a very long first line.
    m_lineEnding = platformLineEnding();
    bool anyLf = false;
    bool anyCr = false;
    for (qint64 position = 0; position < std::min(m_text.size(), kLineEndingScanLimit); position += kIoChunk) {
        const QByteArray chunk = m_text.read(position, kIoChunk);
        const qsizetype newline = chunk.indexOf('\n');
        if (newline < 0) {
            anyCr = anyCr || chunk.contains('\r');
            continue;
        }
        const bool cr = newline > 0 ? chunk.at(newline - 1) == '\r' : position > 0 && m_text.read(position - 1, 1) == "\r";
        m_lineEnding = cr ? LineEnding::CRLF : LineEnding::LF;
        anyLf = true;
        break;
    }
    // Only CR (classic Mac): into memory with LF, so lines work as everywhere else.
    // Only read whole when the start has CR but no LF (not for a long single-line JSON).
    if (!anyLf && anyCr && m_text.size() <= kMaxConvertedSize) {
        QByteArray all = m_text.read(0, m_text.size());
        // Not in binary files (a NUL byte): the hex view must show the bytes of the file.
        if (all.contains('\r') && !all.contains('\n') && !all.contains('\0')) {
            all.replace('\r', '\n');
            m_text = PieceTable::fromBytes(all);
            m_lineEnding = LineEnding::CR;
        }
    }
    updateMixedLineEndings();

    if (m_text.original() && m_text.size() > kSynchronousIndexLimit)
        startIndexing(m_path, skip, source->size());
    else
        rebuildIndexFromText();
    recordDiskState();

    emit reset();
    emit filePathChanged(m_path);
    emit encodingChanged();
    emit lineCountChanged(lineCount());
    emit contentsChanged();
    emit undoAvailabilityChanged();
    updateModified();
    return true;
}

void Document::restoreUnsaved(const QString &filePath, const QByteArray &content, TextEncoding encoding,
                              LineEnding lineEnding)
{
    stopIndexing();
    m_text = PieceTable::fromBytes(content); // in memory: the backup file may be rewritten any time
    m_encoding = encoding;
    m_lineEnding = lineEnding;
    updateMixedLineEndings();
    m_loadWarning.clear();
    m_changes.clear();
    m_undo.clear();
    m_undoIndex = 0;
    m_cleanIndex = -1; // unsaved, and no undo step leads back to the saved state
    m_mergeAllowed = false;
    m_path = filePath.isEmpty() ? QString() : QFileInfo(filePath).absoluteFilePath();
    rebuildIndexFromText();
    recordDiskState();

    emit reset();
    emit filePathChanged(m_path);
    emit encodingChanged();
    emit lineCountChanged(lineCount());
    emit contentsChanged();
    emit undoAvailabilityChanged();
    updateModified();
}

void Document::recordDiskState(qint64 knownSize)
{
    const QFileInfo info(m_path);
    m_diskTail.clear();
    if (m_path.isEmpty() || !info.exists()) {
        m_diskSize = -1;
        m_diskModified = {};
        return;
    }
    m_diskSize = knownSize >= 0 ? knownSize : info.size();
    m_diskModified = info.lastModified();
    if (const auto source = FileSource::open(m_path))
        m_diskTail = source->read(std::max<qint64>(0, m_diskSize - kDiskTailSize), kDiskTailSize);
}

Document::DiskChange Document::diskChange(bool exact) const
{
    if (m_path.isEmpty())
        return DiskChange::None;
    const QFileInfo info(m_path);
    if (!info.exists())
        return m_diskSize < 0 ? DiskChange::None : DiskChange::Removed;
    if (m_diskSize < 0)
        return DiskChange::Changed; // it is back
    const qint64 tailStart = m_diskSize - m_diskTail.size();
    if (exact) {
        const auto source = FileSource::open(m_path); // its size comes from the open file
        if (!source)
            return DiskChange::None; // locked for a moment: try again later
        if (source->size() < m_diskSize)
            return DiskChange::Changed; // e.g. a rotated log
        if (source->read(tailStart, m_diskTail.size()) != m_diskTail)
            return DiskChange::Changed;
        return source->size() > m_diskSize ? DiskChange::Appended : DiskChange::None;
    }
    if (info.size() == m_diskSize && info.lastModified() == m_diskModified)
        return DiskChange::None;
    if (info.size() > m_diskSize) {
        const auto source = FileSource::open(m_path);
        if (source && source->read(tailStart, m_diskTail.size()) == m_diskTail)
            return DiskChange::Appended;
    }
    return DiskChange::Changed;
}

bool Document::appendFromDisk(QString *error, qint64 maxBytes)
{
    if (isModified() || m_indexing || !isByteCompatible(m_encoding.encoding) || maxBytes <= 0
        || diskChange(true) != DiskChange::Appended) {
        if (error)
            *error = tr("Only the appended part of an unchanged document can be loaded.");
        return false;
    }
    const std::shared_ptr<FileSource> original = m_text.original();
    const auto source = original ? original : FileSource::open(m_path, error);
    if (!source)
        return false;
    const qint64 diskSize = source->refreshSize();
    const qint64 newSize = diskSize - m_diskSize > maxBytes ? m_diskSize + maxBytes : diskSize;
    if (newSize <= m_diskSize) {
        if (error)
            *error = tr("The file could not be read.");
        return false;
    }

    for (qint64 filePosition = m_diskSize; filePosition < newSize; filePosition += kIoChunk) {
        const QByteArray chunk = source->read(filePosition, std::min(kIoChunk, newSize - filePosition));
        if (chunk.isEmpty())
            break;
        // A file the document refers to anyway is not copied; otherwise the bytes go into memory
        // (CR files with LF).
        const bool cr = m_lineEnding == LineEnding::CR;
        const Piece piece = original && !cr ? Piece{Piece::Source::Original, filePosition, chunk.size()}
                                            : m_text.appendBytes(cr ? QByteArray(chunk).replace('\r', '\n') : chunk);
        const qint64 position = m_text.size();
        m_text.insert(position, {piece});
        m_index.onInsert(position, m_index.newlineCount(), chunk);
    }
    recordDiskState(newSize); // the size the open file reported (exact also on Windows)
    emit lineCountChanged(lineCount());
    emit contentsChanged();
    return true;
}

bool Document::reload(QString *error)
{
    LoadOptions options;
    options.encoding = m_encoding;
    return load(m_path, error, options);
}

void Document::keepDespiteDiskChange()
{
    recordDiskState();
    m_cleanIndex = -1;
    updateModified();
}

void Document::rebuildIndexFromText()
{
    m_index.reset();
    qint64 newlines = 0;
    std::vector<LineIndex::Checkpoint> checkpoints;
    for (qint64 position = 0; position < m_text.size(); position += kIoChunk) {
        const QByteArray chunk = m_text.read(position, kIoChunk);
        LineIndex::scan(chunk.constData(), chunk.size(), position, m_index.interval(), newlines, checkpoints);
    }
    m_index.appendCheckpoints(checkpoints, newlines, true);
}

void Document::startIndexing(const QString &path, qint64 skip, qint64 fileSize)
{
    m_index.beginIncremental();
    m_indexing = true;
    const quint64 generation = ++m_indexGeneration;
    const qint64 interval = m_index.interval();

    m_indexThread = std::jthread([this, path, skip, fileSize, interval, generation](std::stop_token stop) {
        // A separate handle, so the GUI thread never waits for the indexer's reads.
        const auto source = FileSource::open(path);
        const qint64 total = fileSize - skip;
        qint64 position = skip; // file offset; document offsets are position - skip
        qint64 newlines = 0;
        std::vector<LineIndex::Checkpoint> batch;

        auto publish = [&](bool done) {
            auto checkpoints = std::make_shared<std::vector<LineIndex::Checkpoint>>(std::move(batch));
            batch.clear();
            const int percent = total > 0 ? int((position - skip) * 100 / total) : 100;
            const qint64 scanned = position - skip; // document offsets before this have known line numbers
            QMetaObject::invokeMethod(
                this,
                [this, generation, checkpoints, newlines, percent, done, scanned] {
                    if (generation != m_indexGeneration)
                        return;
                    m_index.appendCheckpoints(*checkpoints, newlines, done, scanned);
                    if (done)
                        m_indexing = false;
                    emit lineCountChanged(lineCount());
                    emit indexingProgress(percent);
                    emit contentsChanged();
                    if (done) {
                        emit undoAvailabilityChanged();
                        emit indexingFinished();
                    }
                },
                Qt::QueuedConnection);
        };

        QElapsedTimer sincePublish;
        sincePublish.start();
        bool published = false; // the first lines are published right away, so the view can move at once
        while (source && position < fileSize && !stop.stop_requested()) {
            const QByteArray chunk = source->read(position, std::min(kIoChunk, fileSize - position));
            if (chunk.isEmpty())
                break;
            LineIndex::scan(chunk.constData(), chunk.size(), position - skip, interval, newlines, batch);
            position += chunk.size();
            if (position < fileSize && (!published || sincePublish.elapsed() >= 100)) {
                publish(false);
                published = true;
                sincePublish.restart();
            }
        }
        if (!stop.stop_requested())
            publish(true); // also after a read error: the document stays usable with what was read
    });
}

void Document::stopIndexing()
{
    if (m_indexThread.joinable()) {
        m_indexThread.request_stop();
        m_indexThread.join();
    }
    ++m_indexGeneration; // drop results that are still queued
    m_indexing = false;
}

// ---------------------------------------------------------------- editing

qint64 Document::countNewlines(qint64 position, qint64 length) const
{
    qint64 count = 0;
    for (qint64 done = 0; done < length;) {
        const QByteArray chunk = m_text.read(position + done, std::min(kIoChunk, length - done));
        if (chunk.isEmpty())
            break;
        count += std::count(chunk.cbegin(), chunk.cend(), '\n');
        done += chunk.size();
    }
    return count;
}

Pieces Document::applyChange(qint64 position, qint64 removeLength, const Pieces &insertPieces)
{
    const qint64 line = m_index.lineOf(m_text, position);
    Pieces removed;
    qint64 removedNewlines = 0;
    qint64 insertedNewlines = 0;

    if (removeLength > 0) {
        removedNewlines = countNewlines(position, removeLength);
        removed = m_text.remove(position, removeLength);
        m_index.onRemove(position, removeLength, removedNewlines);
    }
    qint64 insertedLength = 0;
    if (!insertPieces.empty()) {
        const QByteArray bytes = m_text.bytesOf(insertPieces);
        m_text.insert(position, insertPieces);
        m_index.onInsert(position, line, bytes);
        insertedNewlines = bytes.count('\n');
        insertedLength = bytes.size();
    }
    m_changes.applyEdit(line, removedNewlines, insertedNewlines);
    emit linesEdited(line, removedNewlines, insertedNewlines);
    emit textEdited(position, removeLength, insertedLength, insertedNewlines - removedNewlines);

    if (removedNewlines != insertedNewlines)
        emit lineCountChanged(lineCount());
    emit contentsChanged();
    return removed;
}

void Document::replaceChanged(qint64 position, const QByteArray &old, const QByteArray &bytes)
{
    const qsizetype shorter = std::min(old.size(), bytes.size());
    qsizetype prefix = 0;
    while (prefix < shorter && old[prefix] == bytes[prefix])
        ++prefix;
    qsizetype suffix = 0;
    while (suffix < shorter - prefix && old[old.size() - 1 - suffix] == bytes[bytes.size() - 1 - suffix])
        ++suffix;
    if (prefix + suffix == old.size() && old.size() == bytes.size())
        return; // nothing differs
    replace(position + prefix, old.size() - prefix - suffix, bytes.mid(prefix, bytes.size() - prefix - suffix));
}

void Document::replace(qint64 position, qint64 length, const QByteArray &bytes)
{
    if (isReadOnly())
        return;
    position = std::clamp<qint64>(position, 0, size());
    length = std::clamp<qint64>(length, 0, size() - position);
    if (length == 0 && bytes.isEmpty())
        return;

    EditStep step;
    step.position = position;
    step.removedLength = length;
    step.insertedLength = bytes.size();
    if (!bytes.isEmpty())
        step.inserted = {m_text.appendBytes(bytes)};
    step.removed = applyChange(position, length, step.inserted);
    pushUndo(std::move(step));
    noteInsertedLineEndings(bytes);
    updateModified();
    emit undoAvailabilityChanged();
}

void Document::updateMixedLineEndings()
{
    m_mixedLineEndings = false;
    if (size() > kInMemoryLimit)
        return;
    const QByteArray text = read(0, size());
    if (QByteArrayView(text).first(std::min<qsizetype>(text.size(), 64 * 1024)).contains('\0'))
        return; // binary: line breaks mean nothing
    bool crlf = false, lf = false;
    for (qsizetype i = text.indexOf('\n'); i >= 0 && !(crlf && lf); i = text.indexOf('\n', i + 1))
        (i > 0 && text[i - 1] == '\r' ? crlf : lf) = true;
    m_mixedLineEndings = crlf && lf;
}

void Document::noteInsertedLineEndings(const QByteArray &bytes)
{
    if (m_mixedLineEndings || size() > kInMemoryLimit || !bytes.contains('\n'))
        return;
    // A line break of the other kind than the document's (CR lives as LF).
    const bool crlfDocument = m_lineEnding == LineEnding::CRLF;
    for (qsizetype i = bytes.indexOf('\n'); i >= 0; i = bytes.indexOf('\n', i + 1)) {
        const bool crlf = i > 0 && bytes[i - 1] == '\r';
        if (crlf != crlfDocument) {
            updateMixedLineEndings(); // the document may have had only this kind before
            return;
        }
    }
}

bool Document::canMerge(const EditStep &previous, const EditStep &next)
{
    constexpr qint64 kMaxMergedLength = 4; // one typed character (UTF-8) or a CRLF
    // Typing, also in overwrite mode (one character replaced by one).
    const bool nextIsTyping = next.removedLength <= kMaxMergedLength && next.insertedLength > 0
                              && next.insertedLength <= kMaxMergedLength;
    if (nextIsTyping && previous.insertedLength > 0)
        return next.position == previous.position + previous.insertedLength;

    const bool nextIsDeletion = next.insertedLength == 0 && next.removedLength <= kMaxMergedLength;
    if (nextIsDeletion && previous.insertedLength == 0)
        return next.position + next.removedLength == previous.position // backspace
               || next.position == previous.position;                  // delete
    return false;
}

void Document::beginCompoundEdit()
{
    if (m_compoundDepth++ == 0)
        m_compoundEntryOpen = false;
}

void Document::endCompoundEdit()
{
    if (m_compoundDepth > 0 && --m_compoundDepth == 0) {
        m_compoundEntryOpen = false;
        m_mergeAllowed = false;
    }
}

void Document::truncateRedo()
{
    if (m_undoIndex < qint64(m_undo.size())) {
        m_undo.erase(m_undo.begin() + m_undoIndex, m_undo.end());
        if (m_cleanIndex > m_undoIndex)
            m_cleanIndex = -1;
    }
}

void Document::pushUndo(EditStep step)
{
    truncateRedo();
    if (m_compoundDepth > 0) {
        if (m_compoundEntryOpen) {
            m_undo.back().steps.push_back(std::move(step));
        } else {
            m_undo.push_back(UndoEntry{{std::move(step)}, {}, {}});
            ++m_undoIndex;
            m_compoundEntryOpen = true;
        }
        return;
    }
    if (m_mergeAllowed && !m_undo.empty() && m_undoIndex != m_cleanIndex && !m_undo.back().steps.empty()
        && canMerge(m_undo.back().steps.back(), step)) {
        m_undo.back().steps.push_back(std::move(step));
    } else {
        m_undo.push_back(UndoEntry{{std::move(step)}, {}, {}});
        ++m_undoIndex;
    }
    m_mergeAllowed = true;
}

Document::UndoEntry &Document::propertyEntry()
{
    truncateRedo();
    m_mergeAllowed = false;
    if (m_compoundDepth > 0 && m_compoundEntryOpen)
        return m_undo.back();
    m_undo.push_back(UndoEntry{});
    ++m_undoIndex;
    m_compoundEntryOpen = m_compoundDepth > 0;
    return m_undo.back();
}

void Document::recordEncodingChange(TextEncoding before, TextEncoding after)
{
    UndoEntry &entry = propertyEntry();
    if (!entry.encodingBefore)
        entry.encodingBefore = before;
    entry.encodingAfter = after;
}

bool Document::convertLineEndings(LineEnding ending, QString *error)
{
    if (isReadOnly() || size() > kMaxConvertedSize) {
        if (error)
            *error = m_indexing           ? tr("The file is still being indexed.")
                     : isReadOnly()         ? tr("The document is read-only.")
                                  : tr("Documents larger than %1 MB cannot be converted.")
                                        .arg(kMaxConvertedSize / (1024 * 1024));
        return false;
    }
    const QByteArray old = read(0, size());
    QByteArray converted = old;
    converted.replace("\r\n", "\n"); // LF and CR are '\n' in memory
    if (ending == LineEnding::CRLF)
        converted.replace("\n", "\r\n");
    if (converted == old && ending == m_lineEnding)
        return true;
    beginCompoundEdit();
    replaceChanged(0, old, converted); // from the first to the last line break that changes
    UndoEntry &entry = propertyEntry();
    if (!entry.lineEndingBefore)
        entry.lineEndingBefore = m_lineEnding;
    entry.lineEndingAfter = ending;
    m_lineEnding = ending;
    m_mixedLineEndings = false;
    endCompoundEdit();
    updateModified();
    emit undoAvailabilityChanged();
    return true;
}

qint64 Document::undo()
{
    if (!canUndo())
        return -1;
    const UndoEntry &entry = m_undo[size_t(--m_undoIndex)];
    qint64 caret = 0;
    for (auto step = entry.steps.rbegin(); step != entry.steps.rend(); ++step) {
        applyChange(step->position, step->insertedLength, step->removed);
        caret = step->position + step->removedLength;
    }
    if (entry.encodingBefore)
        setEncoding(*entry.encodingBefore);
    if (entry.lineEndingBefore)
        m_lineEnding = *entry.lineEndingBefore;
    updateMixedLineEndings();
    m_mergeAllowed = false;
    updateModified();
    emit undoAvailabilityChanged();
    return caret;
}

qint64 Document::redo()
{
    if (!canRedo())
        return -1;
    const UndoEntry &entry = m_undo[size_t(m_undoIndex++)];
    qint64 caret = 0;
    for (const EditStep &step : entry.steps) {
        applyChange(step.position, step.removedLength, step.inserted);
        caret = step.position + step.insertedLength;
    }
    if (entry.encodingAfter)
        setEncoding(*entry.encodingAfter);
    if (entry.lineEndingAfter)
        m_lineEnding = *entry.lineEndingAfter;
    updateMixedLineEndings();
    m_mergeAllowed = false;
    updateModified();
    emit undoAvailabilityChanged();
    return caret;
}

void Document::markUnmodified()
{
    m_cleanIndex = m_undoIndex;
    m_changes.clear();
    updateModified();
}

void Document::updateModified()
{
    const bool modified = isModified();
    if (modified != m_wasModified) {
        m_wasModified = modified;
        emit modificationChanged(modified);
    }
}

// ---------------------------------------------------------------- encoding

QByteArray Document::encodeText(const QString &text, int *unrepresentable) const
{
    return wplus::encodeText(text, textEncoding(), unrepresentable);
}

void Document::setEncoding(TextEncoding encoding)
{
    // UTF-16/32 documents live in memory; they must not refer to a file any more.
    if (!isByteCompatible(encoding.encoding) && m_text.original()) {
        materializeUndoHistory();
        m_text.detachFromOriginal();
    }
    m_encoding = encoding;
    emit encodingChanged();
    emit contentsChanged();
}

void Document::setInitialEncoding(TextEncoding encoding)
{
    if (size() == 0 && m_undo.empty())
        setEncoding(encoding);
}

void Document::markUnsaved()
{
    if (m_cleanIndex == -1)
        return;
    const bool was = isModified();
    m_cleanIndex = -1;
    if (!was)
        emit modificationChanged(true);
}

void Document::setWriteProtected(bool on)
{
    if (on == m_writeProtected)
        return;
    m_writeProtected = on;
    m_mergeAllowed = false;
    emit writeProtectionChanged(on);
    emit undoAvailabilityChanged();
}

void Document::setReading(bool on)
{
    if (on == m_reading)
        return;
    m_reading = on;
    m_mergeAllowed = false;
    emit writeProtectionChanged(m_writeProtected);
    emit undoAvailabilityChanged();
}

bool Document::reinterpret(TextEncoding encoding)
{
    if (!isByteCompatible(encoding.encoding) || !isByteCompatible(m_encoding.encoding) || encoding == m_encoding)
        return false;
    if (encoding.bom != m_encoding.bom && isReadOnly()) // adding or removing a BOM changes the file
        return false;
    if (encoding.bom != m_encoding.bom) // the saved file changes: make it an undoable edit
        recordEncodingChange(m_encoding, encoding);
    setEncoding(encoding);
    updateModified();
    emit undoAvailabilityChanged();
    return true;
}

int Document::unrepresentableIn(TextEncoding encoding) const
{
    if (internalEncoding(encoding.encoding) == textEncoding() || size() > kMaxConvertedSize)
        return 0;
    int count = 0;
    wplus::encodeText(decodeToString(read(0, size()), textEncoding()), internalEncoding(encoding.encoding), &count);
    return count;
}

bool Document::convertTo(TextEncoding encoding, QString *error, int *unrepresentable)
{
    if (unrepresentable)
        *unrepresentable = 0;
    if (encoding == m_encoding)
        return true;
    if (isReadOnly() || size() > kMaxConvertedSize) {
        if (error)
            *error = m_indexing           ? tr("The file is still being indexed.")
                     : isReadOnly()         ? tr("The document is read-only.")
                                  : tr("Documents larger than %1 MB cannot be converted.")
                                        .arg(kMaxConvertedSize / (1024 * 1024));
        return false;
    }

    // The bytes change only if the document's internal encoding changes
    // (e.g. Windows-1252 -> UTF-8, but not UTF-8 -> UTF-16, which is UTF-8 inside).
    const Encoding from = textEncoding();
    const Encoding to = internalEncoding(encoding.encoding);
    beginCompoundEdit();
    if (from != to) {
        const QByteArray old = read(0, size());
        const QByteArray converted = wplus::encodeText(decodeToString(old, from), to, unrepresentable);
        if (converted != old)
            replace(0, size(), converted);
    }
    recordEncodingChange(m_encoding, encoding);
    setEncoding(encoding);
    endCompoundEdit();
    updateModified();
    emit undoAvailabilityChanged();
    return true;
}

void Document::materializeUndoHistory()
{
    // Removed text in the undo history may still refer to the original file.
    // Copying it is cheap: it is usually small.
    for (UndoEntry &entry : m_undo) {
        for (EditStep &step : entry.steps) {
            step.removed = m_text.materialized(step.removed);
            step.inserted = m_text.materialized(step.inserted);
        }
    }
}

// ---------------------------------------------------------------- saving

bool Document::save(QString *error, const SaveProgress &progress)
{
    if (m_path.isEmpty()) {
        if (error)
            *error = tr("The document has no file name yet.");
        return false;
    }
    return saveAs(m_path, error, progress);
}

bool Document::saveAs(const QString &path, QString *error, const SaveProgress &progress)
{
    if (m_indexing) {
        if (error)
            *error = tr("The file is still being indexed.");
        return false;
    }

    const QString previousPath = m_path;
    const QByteArray bom = bomBytes(m_encoding);
    const bool byteCompatible = isByteCompatible(m_encoding.encoding);
    // The file we read from is about to be replaced, so the undo history must stop referring to it.
    materializeUndoHistory();
    // CR: the file will differ from the text in memory, so the text stops referring to it.
    if (m_lineEnding == LineEnding::CR && m_text.original())
        m_text.detachFromOriginal();
    const std::shared_ptr<FileSource> previous = m_text.original();
    // Another program (a virus scanner, an indexer, a backup or sync tool) may hold the
    // file for a moment right after it was written; replacing it then fails with "access
    // denied". The save is tried again a few times before it counts as failed.
    for (int attempt = 0;; ++attempt) {
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly)) {
            if (error)
                *error = out.errorString();
            return false;
        }
        const auto write = [&](const QByteArray &bytes) {
            if (out.write(bytes) == bytes.size())
                return true;
            if (error)
                *error = out.errorString();
            out.cancelWriting();
            return false;
        };
        if (!write(bom))
            return false;
        const bool cr = m_lineEnding == LineEnding::CR; // LF in memory, CR in the file
        if (byteCompatible) {
            for (qint64 position = 0; position < size(); position += kIoChunk) {
                if (!write(cr ? m_text.read(position, kIoChunk).replace('\n', '\r') : m_text.read(position, kIoChunk)))
                    return false;
                if (progress)
                    progress(std::min(position + kIoChunk, size()), size());
            }
        } else if (!write(convertFromUtf8(cr ? m_text.read(0, size()).replace('\n', '\r') : m_text.read(0, size()),
                                          m_encoding.encoding))) {
            return false;
        }

        // On Windows the target cannot be replaced while we hold a handle to it.
        if (previous)
            previous->close();
        if (out.commit())
            break;
        if (previous)
            previous->reopen();
        if (attempt + 1 >= kSaveAttempts) {
            if (error)
                *error = out.errorString();
            return false;
        }
        QThread::msleep(kSaveRetryDelayMs << attempt); // 100, 200, 400, 800 ms
    }

    if (byteCompatible && previous && m_lineEnding != LineEnding::CR) { // documents in memory stay there; CR differs from the file
        auto saved = FileSource::open(path, error);
        if (!saved)
            return false;
        m_text.resetToOriginal(std::move(saved), bom.size()); // same content, so the line index stays valid
    }

    m_changes.markSaved();
    m_cleanIndex = m_undoIndex;
    m_path = QFileInfo(path).absoluteFilePath(); // recordDiskState() reads the new file
    recordDiskState();
    m_mergeAllowed = false;
    if (m_path != previousPath)
        emit filePathChanged(m_path);
    updateModified();
    emit contentsChanged();
    return true;
}

bool Document::renameFile(const QString &newPath, QString *error)
{
    const QString target = QFileInfo(newPath).absoluteFilePath();
    if (m_path.isEmpty() || target == m_path)
        return false;
    if (QFileInfo::exists(target)) {
        if (error)
            *error = tr("A file with this name already exists.");
        return false;
    }
    QFile file(m_path);
    if (!file.rename(target)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    m_path = target;
    recordDiskState();
    emit filePathChanged(m_path);
    return true;
}

} // namespace wplus
