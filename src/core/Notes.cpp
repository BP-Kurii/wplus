#include "Notes.h"

#include "Document.h"
#include "SaveFile.h"
#include "TextPosition.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStringDecoder>
#include <QSysInfo>

#include <algorithm>

namespace wplus {

namespace {

constexpr int kFormatVersion = 1;

QString formatName(AnnotationKind kind)
{
    return kind == AnnotationKind::Markers ? QStringLiteral("wplus-markers") : QStringLiteral("wplus-notes");
}

// Bytes as readable text when they are valid UTF-8, else as hex (key + "Hex").
void putBytes(QJsonObject &object, const QString &key, const QByteArray &bytes)
{
    if (bytes.isEmpty())
        return;
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString text = decoder(bytes);
    if (!decoder.hasError() && text.toUtf8() == bytes)
        object.insert(key, text);
    else
        object.insert(key + QStringLiteral("Hex"), QString::fromLatin1(bytes.toHex()));
}

QByteArray takeBytes(const QJsonObject &object, const QString &key)
{
    if (const QJsonValue hex = object.value(key + QStringLiteral("Hex")); hex.isString())
        return QByteArray::fromHex(hex.toString().toLatin1());
    return object.value(key).toString().toUtf8();
}

QString isoTime(const QDateTime &time)
{
    return time.isValid() ? time.toUTC().toString(Qt::ISODateWithMs) : QString();
}

QDateTime fromIso(const QJsonValue &value)
{
    return QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
}

int commonSuffix(const QByteArray &a, const QByteArray &b)
{
    int n = 0;
    while (n < a.size() && n < b.size() && a[a.size() - 1 - n] == b[b.size() - 1 - n])
        ++n;
    return n;
}

int commonPrefix(const QByteArray &a, const QByteArray &b)
{
    int n = 0;
    while (n < a.size() && n < b.size() && a[n] == b[n])
        ++n;
    return n;
}

// UTF-8 text is not cut inside a character (the context stays readable in the notes file).
void trimToCharacters(QByteArray &before, QByteArray &after, Encoding encoding)
{
    if (encoding != Encoding::Utf8)
        return;
    int skip = 0;
    while (skip < 3 && skip < before.size() && (uchar(before[skip]) & 0xC0) == 0x80)
        ++skip;
    before.remove(0, skip);
    // A lead byte near the end whose sequence does not fit.
    for (int back = 1; back <= 4 && back <= after.size(); ++back) {
        const uchar c = uchar(after[after.size() - back]);
        if ((c & 0xC0) == 0x80)
            continue;
        const int need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        if (need > back)
            after.chop(back);
        break;
    }
}

} // namespace

// ---------------------------------------------------------------- the file

QByteArray NotesFile::toJson() const
{
    QJsonArray files;
    for (const NotedFile &file : this->files) {
        QJsonArray notes;
        for (const NoteRecord &note : file.notes) {
            QJsonObject object{{QStringLiteral("id"), note.id},
                               {QStringLiteral("text"), note.text},
                               {QStringLiteral("author"), note.author},
                               {QStringLiteral("created"), isoTime(note.created)},
                               {QStringLiteral("modified"), isoTime(note.modified)},
                               {QStringLiteral("offset"), note.anchor.offset},
                               {QStringLiteral("length"), note.anchor.length},
                               {QStringLiteral("line"), note.anchor.line},
                               {QStringLiteral("column"), note.anchor.column}};
            if (kind == AnnotationKind::Markers)
                object.insert(QStringLiteral("color"), QStringLiteral("#%1").arg(note.color, 8, 16, QLatin1Char('0')));
            putBytes(object, QStringLiteral("selected"), note.anchor.selected);
            putBytes(object, QStringLiteral("before"), note.anchor.before);
            putBytes(object, QStringLiteral("after"), note.anchor.after);
            notes.append(object);
        }
        QJsonObject entry{{QStringLiteral("path"), file.path},
                          {QStringLiteral("size"), file.size},
                          {QStringLiteral("modified"), isoTime(file.fileModified)},
                          {QStringLiteral("notes"), notes}};
        if (!file.sha256.isEmpty())
            entry.insert(QStringLiteral("sha256"), file.sha256);
        files.append(entry);
    }
    const QJsonObject root{{QStringLiteral("format"), formatName(kind)},
                           {QStringLiteral("version"), kFormatVersion},
                           {QStringLiteral("files"), files}};
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool NotesFile::fromJson(const QByteArray &json, NotesFile *out, QString *error, AnnotationKind kind)
{
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parse);
    if (!document.isObject() || document.object().value(QStringLiteral("format")).toString() != formatName(kind)) {
        if (error)
            *error = parse.error != QJsonParseError::NoError ? parse.errorString()
                     : kind == AnnotationKind::Markers ? QStringLiteral("not a w+ markers file")
                                                       : QStringLiteral("not a w+ notes file");
        return false;
    }
    NotesFile result;
    result.kind = kind;
    for (const QJsonValue &value : document.object().value(QStringLiteral("files")).toArray()) {
        const QJsonObject entry = value.toObject();
        NotedFile file;
        file.path = entry.value(QStringLiteral("path")).toString();
        if (file.path.isEmpty())
            continue;
        file.size = entry.value(QStringLiteral("size")).toInteger(-1);
        file.fileModified = fromIso(entry.value(QStringLiteral("modified")));
        file.sha256 = entry.value(QStringLiteral("sha256")).toString();
        for (const QJsonValue &noteValue : entry.value(QStringLiteral("notes")).toArray()) {
            const QJsonObject object = noteValue.toObject();
            NoteRecord note;
            note.id = object.value(QStringLiteral("id")).toString();
            note.text = object.value(QStringLiteral("text")).toString();
            note.author = object.value(QStringLiteral("author")).toString();
            if (const QString color = object.value(QStringLiteral("color")).toString(); color.startsWith(QLatin1Char('#')))
                note.color = color.mid(1).toUInt(nullptr, 16);
            note.created = fromIso(object.value(QStringLiteral("created")));
            note.modified = fromIso(object.value(QStringLiteral("modified")));
            note.anchor.offset = object.value(QStringLiteral("offset")).toInteger(-1);
            note.anchor.length = std::max<qint64>(0, object.value(QStringLiteral("length")).toInteger(0));
            note.anchor.line = object.value(QStringLiteral("line")).toInteger(0);
            note.anchor.column = object.value(QStringLiteral("column")).toInteger(0);
            note.anchor.selected = takeBytes(object, QStringLiteral("selected"));
            note.anchor.before = takeBytes(object, QStringLiteral("before"));
            note.anchor.after = takeBytes(object, QStringLiteral("after"));
            if (!note.id.isEmpty())
                file.notes.push_back(std::move(note));
        }
        result.files.push_back(std::move(file));
    }
    *out = std::move(result);
    return true;
}

bool NotesFile::read(const QString &path, NotesFile *out, QString *error, AnnotationKind kind)
{
    QFile file(path);
    if (!file.exists()) {
        *out = {};
        out->kind = kind;
        return true;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return fromJson(file.readAll(), out, error, kind);
}

bool NotesFile::write(const QString &path, QString *error) const
{
    return writeFileReplacing(path, toJson(), error);
}

NotedFile *NotesFile::find(const QString &key)
{
    for (NotedFile &file : files)
        if (file.path == key)
            return &file;
    return nullptr;
}

const NotedFile *NotesFile::find(const QString &key) const
{
    return const_cast<NotesFile *>(this)->find(key);
}

void NotesFile::put(const QString &key, NotedFile entry)
{
    entry.path = key;
    const auto it = std::find_if(files.begin(), files.end(), [&](const NotedFile &file) { return file.path == key; });
    if (entry.notes.empty()) {
        if (it != files.end())
            files.erase(it);
        return;
    }
    if (it != files.end())
        *it = std::move(entry);
    else
        files.push_back(std::move(entry));
}

QString localNotesFileName(AnnotationKind kind)
{
    return kind == AnnotationKind::Markers ? QStringLiteral(".marker.wplus") : QStringLiteral(".notes.wplus");
}

QString notesKey(const QString &notesFile, const QString &documentPath)
{
    const QString absolute = QFileInfo(documentPath).absoluteFilePath();
    if (notesFile.isEmpty())
        return QDir::fromNativeSeparators(absolute);
    return QDir::fromNativeSeparators(QFileInfo(notesFile).absoluteDir().relativeFilePath(absolute));
}

QString userNotesFile(const QString &notesFolder, const QString &documentPath, AnnotationKind kind)
{
    QString key = notesKey({}, documentPath);
#ifdef Q_OS_WIN
    key = key.toLower(); // C:/A.txt and c:/a.txt are one file
#endif
    const QByteArray hash = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex().left(16);
    return QDir(notesFolder).filePath(QFileInfo(documentPath).fileName() + QLatin1Char('-') + QString::fromLatin1(hash)
                                      + localNotesFileName(kind));
}

// ---------------------------------------------------------------- places

NoteAnchor anchorOf(const Document &document, qint64 start, qint64 end)
{
    NoteAnchor anchor;
    const qint64 size = document.size();
    start = std::clamp<qint64>(start, 0, size);
    end = std::clamp<qint64>(end, start, size);
    anchor.offset = start;
    anchor.length = end - start;
    anchor.selected = document.read(start, std::min<qint64>(anchor.length, kNoteSelectedMax));
    const qint64 beforeStart = std::max<qint64>(0, start - kNoteContext);
    anchor.before = document.read(beforeStart, start - beforeStart);
    anchor.after = document.read(end, std::min<qint64>(kNoteContext, size - end));
    trimToCharacters(anchor.before, anchor.after, document.textEncoding());
    const auto [line, column] = lineColumnOf(document, start);
    anchor.line = std::max<qint64>(0, line);
    anchor.column = std::max<qint64>(0, column);
    return anchor;
}

TextNote::Place locateNote(const Document &document, const NoteAnchor &anchor, qint64 *start, qint64 *end)
{
    const qint64 size = document.size();
    const qint64 length = anchor.length;
    const bool truncated = anchor.selected.size() < length; // longer than kNoteSelectedMax: its start is searched
    // 1. The old place, unchanged.
    if (anchor.offset >= 0 && anchor.offset + length <= size) {
        const qint64 from = anchor.offset - anchor.before.size();
        if (from >= 0) {
            const QByteArray here = document.read(from, anchor.before.size() + anchor.selected.size() + anchor.after.size());
            const QByteArray expected = anchor.before + anchor.selected
                                      + (truncated ? QByteArray() : anchor.after);
            if (here.startsWith(expected)) {
                *start = anchor.offset;
                *end = anchor.offset + length;
                return TextNote::Place::Kept;
            }
        }
    }
    // 2. By its text: in the whole text up to 32 MB, else near its old place.
    // A point note is searched by the start of the text after it (or the end of the text before it).
    QByteArray needle = anchor.selected;
    qint64 needleOffset = 0; // where the note starts relative to the needle
    if (needle.isEmpty() && !anchor.after.isEmpty()) {
        needle = anchor.after.left(16);
    } else if (needle.isEmpty()) {
        needle = anchor.before.right(16);
        needleOffset = needle.size();
    }
    if (!needle.isEmpty()) {
        constexpr qint64 kWhole = 32 * 1024 * 1024;
        constexpr qint64 kNear = 8 * 1024 * 1024;
        const qint64 center = std::clamp<qint64>(anchor.offset, 0, size);
        const qint64 windowStart = size <= kWhole ? 0 : std::max<qint64>(0, center - kNear);
        const qint64 windowEnd = size <= kWhole ? size : std::min(size, center + kNear);
        const QByteArray window = document.read(windowStart, windowEnd - windowStart);
        const qint64 marked = anchor.selected.isEmpty() ? 0 : (truncated ? qint64(anchor.selected.size()) : length);
        qint64 bestAt = -1;
        int bestScore = -1;
        qint64 bestDistance = 0;
        int found = 0;
        for (qsizetype at = window.indexOf(needle); at >= 0 && found < 100000; at = window.indexOf(needle, at + 1)) {
            ++found;
            const qsizetype noteAt = at + needleOffset; // in the window
            const qsizetype b = std::max<qsizetype>(0, noteAt - anchor.before.size());
            int score = commonSuffix(anchor.before, window.mid(b, noteAt - b));
            if (!truncated)
                score += commonPrefix(anchor.after, window.mid(noteAt + marked, anchor.after.size()));
            const qint64 distance = std::abs(windowStart + noteAt - anchor.offset);
            if (score > bestScore || (score == bestScore && distance < bestDistance)) {
                bestScore = score;
                bestAt = windowStart + noteAt;
                bestDistance = distance;
            }
        }
        // A short marked word without any context that fits is no proof; with one occurrence it is.
        const qsizetype context = anchor.before.size() + (truncated ? 0 : anchor.after.size());
        const int needed = int(std::min<qsizetype>(context, 6)) + (anchor.selected.isEmpty() ? int(needle.size()) : 0);
        const bool trusted = bestAt >= 0 && (found == 1 || context == 0 || bestScore >= needed || anchor.selected.size() >= 16);
        if (trusted) {
            *start = bestAt;
            *end = anchor.selected.isEmpty() ? bestAt : bestAt + length;
            *end = std::min(*end, size);
            return bestAt == anchor.offset ? TextNote::Place::Kept : TextNote::Place::Found;
        }
    }
    // 3. Its line and column, else its old offset.
    qint64 at = -1;
    if (anchor.line > 0)
        at = offsetOfLineColumn(document, anchor.line, std::max<qint64>(1, anchor.column));
    if (at < 0)
        at = std::clamp<qint64>(anchor.offset, 0, size);
    *start = *end = std::clamp<qint64>(at, 0, size);
    return TextNote::Place::Lost;
}

QString fileSha256(const QString &path, const std::atomic_bool *cancel)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        if (cancel && *cancel)
            return {};
        const QByteArray block = file.read(1 << 20);
        if (block.isEmpty() && file.error() != QFileDevice::NoError)
            return {};
        hash.addData(block);
    }
    return QString::fromLatin1(hash.result().toHex());
}

QString defaultNoteAuthor()
{
    QString login = qEnvironmentVariable("USERNAME");
    if (login.isEmpty())
        login = qEnvironmentVariable("USER");
    if (login.isEmpty())
        login = qEnvironmentVariable("LOGNAME");
    const QString computer = QSysInfo::machineHostName();
    if (login.isEmpty())
        return computer;
    return computer.isEmpty() ? login : QStringLiteral("%1 (%2)").arg(login, computer);
}

} // namespace wplus
