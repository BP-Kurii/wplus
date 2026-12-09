#include "NotesStore.h"

#include "core/Document.h"
#include "core/ProjectRoot.h"
#include "core/TextMarks.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QCoreApplication>

#include <algorithm>

namespace wplus {

namespace {

// What the worker found out about the file on disk compared with the notes' entries.
enum FileState { Unknown = 0, Unchanged = 1, Changed = 2 };

} // namespace

NotesStore::NotesStore(AnnotationKind kind, QObject *parent)
    : QObject(parent)
    , m_kind(kind)
{
    m_pool.setMaxThreadCount(1);
}

NotesStore::~NotesStore()
{
    m_pool.waitForDone();
}

void NotesStore::setOptions(const Options &options)
{
    m_options = options;
}

QString NotesStore::author() const
{
    return m_options.author.trimmed().isEmpty() ? defaultNoteAuthor() : m_options.author.trimmed();
}

void NotesStore::flush()
{
    m_pool.waitForDone();
    QCoreApplication::sendPostedEvents(this);
}

QStringList NotesStore::sourcesFor(const QString &path, const QString &folder, AnnotationKind kind)
{
    const QFileInfo file(path);
    QString local;
    walkUpwards(file.absolutePath(), [&](const QDir &dir) {
        const QString candidate = dir.filePath(localNotesFileName(kind));
        if (QFileInfo(candidate).isFile()) {
            local = candidate;
            return true;
        }
        return false;
    });
    if (local.isEmpty())
        local = file.absoluteDir().filePath(localNotesFileName(kind));
    return {userNotesFile(folder, path, kind), local};
}

const std::vector<TextNote> &NotesStore::items(const Document *document) const
{
    return m_kind == AnnotationKind::Markers ? document->marks()->markers() : document->marks()->notes();
}

void NotesStore::setItems(Tracked &tracked, std::vector<TextNote> list)
{
    tracked.applying = true;
    if (m_kind == AnnotationKind::Markers)
        tracked.document->marks()->setMarkers(std::move(list));
    else
        tracked.document->marks()->setNotes(std::move(list));
    tracked.applying = false;
}

NotesStore::Tracked *NotesStore::find(const Document *document)
{
    for (const auto &tracked : m_tracked)
        if (tracked->document == document)
            return tracked.get();
    return nullptr;
}

void NotesStore::attach(Document *document)
{
    if (!document || find(document))
        return;
    auto owned = std::make_unique<Tracked>();
    owned->document = document;
    Tracked *tracked = owned.get();
    m_tracked.push_back(std::move(owned));

    connect(document, &QObject::destroyed, this, [this, tracked] {
        std::erase_if(m_tracked, [tracked](const auto &t) { return t.get() == tracked; });
    });
    TextMarks *marks = document->marks();
    const auto changed = [this, tracked](bool byUser) {
        if (byUser && !tracked->applying)
            save(*tracked);
    };
    if (m_kind == AnnotationKind::Markers)
        connect(marks, &TextMarks::markersChanged, this, changed);
    else
        connect(marks, &TextMarks::notesChanged, this, changed);
    connect(document, &Document::reset, this, [tracked] { tracked->resetPending = true; });
    connect(document, &Document::filePathChanged, this, [this, tracked](const QString &path) {
        const bool reset = std::exchange(tracked->resetPending, false);
        if (reset && path == tracked->path)
            relocate(*tracked); // reloaded from disk: the same file, maybe changed
        else if (reset)
            load(*tracked); // another file in this document
        else if (!items(tracked->document).empty())
            save(*tracked); // "Save As": the notes go with the file
    });
    connect(document, &Document::modificationChanged, this, [this, tracked](bool modified) {
        // Saved: the notes again, with the saved file's hash.
        if (!modified && !items(tracked->document).empty() && !tracked->path.isEmpty())
            save(*tracked);
    });
    if (!document->filePath().isEmpty())
        load(*tracked);
}

// ---------------------------------------------------------------- loading

void NotesStore::load(Tracked &tracked)
{
    Document *document = tracked.document;
    if (!document)
        return;
    tracked.path = document->filePath();
    tracked.sources.clear();
    tracked.anchors.clear();
    const quint64 generation = ++tracked.generation;
    if (tracked.path.isEmpty())
        return;
    const QString path = tracked.path;
    const QString folder = m_options.folder;
    Tracked *key = &tracked;
    QPointer<NotesStore> self(this);
    const AnnotationKind kind = m_kind;
    m_pool.start([self, key, path, folder, generation, kind] {
        const QStringList sources = sourcesFor(path, folder, kind);
        std::vector<NotedFile> entries(sources.size());
        QStringList errors;
        for (int i = 0; i < sources.size(); ++i) {
            NotesFile file;
            QString error;
            if (!NotesFile::read(sources[i], &file, &error, kind)) {
                errors << QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(sources[i]), error);
                continue;
            }
            if (const NotedFile *entry = file.find(notesKey(i == 0 ? QString() : sources[i], path)))
                entries[size_t(i)] = *entry;
        }
        // Is the file the one the notes were written for?
        int state = Unknown;
        const QFileInfo info(path);
        for (const NotedFile &entry : entries) {
            if (entry.notes.empty() || entry.sha256.isEmpty())
                continue;
            if (entry.size != info.size()) {
                state = Changed;
                break;
            }
            state = fileSha256(path) == entry.sha256 ? Unchanged : Changed;
            if (state == Changed)
                break;
        }
        QMetaObject::invokeMethod(self.data(), [self, key, generation, sources, entries = std::move(entries), state, errors] {
            if (!self)
                return;
            for (const QString &error : errors)
                emit self->failed(error);
            const auto it = std::find_if(self->m_tracked.begin(), self->m_tracked.end(),
                                         [key](const auto &t) { return t.get() == key; });
            if (it != self->m_tracked.end())
                self->apply(**it, generation, sources, std::move(entries), state);
        });
    });
}

void NotesStore::apply(Tracked &tracked, quint64 generation, const QStringList &sources, std::vector<NotedFile> entries,
                       int fileState)
{
    Document *document = tracked.document;
    if (!document || generation != tracked.generation)
        return;
    tracked.sources = sources;
    tracked.anchors.clear();
    std::vector<TextNote> notes;
    int lost = 0;
    int found = 0;
    QDateTime newest;
    const bool exact = fileState == Unchanged && !document->isModified();
    for (size_t i = 0; i < entries.size(); ++i) {
        for (const NoteRecord &record : entries[i].notes) {
            TextNote note;
            note.id = record.id;
            note.text = record.text;
            note.color = record.color;
            note.author = record.author;
            note.created = record.created;
            note.modified = record.modified;
            note.source = int(i);
            if (exact && record.anchor.offset >= 0 && record.anchor.offset + record.anchor.length <= document->size()) {
                note.start = record.anchor.offset;
                note.end = record.anchor.offset + record.anchor.length;
                note.place = TextNote::Place::Kept;
            } else {
                note.place = locateNote(*document, record.anchor, &note.start, &note.end);
            }
            lost += note.place == TextNote::Place::Lost;
            found += note.place == TextNote::Place::Found;
            if (record.modified.isValid() && (!newest.isValid() || record.modified > newest))
                newest = record.modified;
            tracked.anchors.insert(note.id, record.anchor);
            notes.push_back(std::move(note));
        }
    }
    setItems(tracked, std::move(notes));
    if (fileState == Changed)
        emit fileChanged(document, found, lost);
    if (m_kind == AnnotationKind::Markers) { // no column with a status line
        emit loaded(document);
        return;
    }

    QString status;
    bool warning = false;
    if (!document->marks()->notes().empty()) {
        const QString when = newest.isValid() ? QLocale().toString(newest.toLocalTime(), QLocale::ShortFormat) : QString();
        if (fileState == Unchanged) {
            status = tr("File unchanged since the notes (SHA-256)");
        } else if (fileState == Changed) {
            warning = true;
            status = when.isEmpty() ? tr("The file has changed since the notes were written")
                                    : tr("The file has changed since the notes of %1").arg(when);
            if (lost > 0)
                status += QStringLiteral(" · ") + tr("%n note(s) not found again", nullptr, lost);
            else if (found > 0)
                status += QStringLiteral(" · ") + tr("%n note(s) found again", nullptr, found);
        } else if (lost > 0) {
            warning = true;
            status = tr("%n note(s) not found again", nullptr, lost);
        }
    }
    document->marks()->setNotesStatus(status, warning);
    emit loaded(document);
}

void NotesStore::relocate(Tracked &tracked)
{
    Document *document = tracked.document;
    if (!document)
        return;
    std::vector<TextNote> notes = items(document);
    if (notes.empty())
        return;
    for (TextNote &note : notes) {
        const auto anchor = tracked.anchors.constFind(note.id);
        if (anchor == tracked.anchors.cend())
            continue; // written after the last save; documentReset kept it where it fits
        note.place = locateNote(*document, *anchor, &note.start, &note.end);
    }
    setItems(tracked, std::move(notes));
}

// ---------------------------------------------------------------- saving

void NotesStore::save(Tracked &tracked)
{
    Document *document = tracked.document;
    if (!document || document->filePath().isEmpty())
        return;
    if (document->filePath() != tracked.path) { // "Save As" (or the first save): new notes files
        tracked.path = document->filePath();
        tracked.sources.clear();
        std::vector<TextNote> notes = items(document);
        for (TextNote &note : notes)
            note.source = -1;
        setItems(tracked, std::move(notes));
    }
    // New notes go where the settings say; every note's place as it is now.
    const int preferred = int(m_options.storage);
    std::vector<TextNote> notes = items(document);
    bool sourcesChanged = false;
    std::array<std::vector<NoteRecord>, 2> records;
    tracked.anchors.clear();
    for (TextNote &note : notes) {
        if (note.source < 0 || note.source > 1) {
            note.source = preferred;
            sourcesChanged = true;
        }
        NoteRecord record;
        record.id = note.id;
        record.text = note.text;
        record.color = note.color;
        record.author = note.author;
        record.created = note.created;
        record.modified = note.modified;
        record.anchor = anchorOf(*document, note.start, note.end);
        tracked.anchors.insert(note.id, record.anchor);
        records[size_t(note.source)].push_back(std::move(record));
    }
    if (sourcesChanged)
        setItems(tracked, std::move(notes));
    // The file's hash only fits the anchors while the text is the saved one.
    const bool hashFile = !document->isModified();
    const QString path = tracked.path;
    const QString folder = m_options.folder;
    const QStringList known = tracked.sources;
    Tracked *key = &tracked;
    QPointer<NotesStore> self(this);
    const AnnotationKind kind = m_kind;
    m_pool.start([self, key, path, folder, known, records = std::move(records), hashFile, kind] {
        const QStringList sources = known.size() == 2 ? known : sourcesFor(path, folder, kind);
        NotedFile fresh;
        if (hashFile) {
            const QFileInfo info(path);
            fresh.size = info.size();
            fresh.fileModified = info.lastModified().toUTC();
            fresh.sha256 = fileSha256(path);
        }
        QStringList errors;
        for (int i = 0; i < 2; ++i) {
            const QString &notesPath = sources[i];
            NotesFile file;
            QString error;
            if (!NotesFile::read(notesPath, &file, &error, kind)) {
                errors << QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(notesPath), error);
                continue; // never overwrite a file we cannot read
            }
            const QString name = notesKey(i == 0 ? QString() : notesPath, path);
            const NotedFile *old = file.find(name);
            if (!old && records[size_t(i)].empty())
                continue; // nothing there, nothing to put there
            NotedFile entry = hashFile || !old ? fresh : *old;
            entry.notes = records[size_t(i)];
            file.put(name, std::move(entry));
            if (file.files.empty()) {
                QFile::remove(notesPath); // no notes left in it
                continue;
            }
            if (!file.write(notesPath, &error))
                errors << QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(notesPath), error);
        }
        QMetaObject::invokeMethod(self.data(), [self, key, sources, errors, hashFile] {
            if (!self)
                return;
            for (const QString &error : errors)
                emit self->failed(error);
            const auto it = std::find_if(self->m_tracked.begin(), self->m_tracked.end(),
                                         [key](const auto &t) { return t.get() == key; });
            if (it == self->m_tracked.end() || !(*it)->document)
                return;
            (*it)->sources = sources;
            if (hashFile && self->m_kind == AnnotationKind::Notes) // the notes are now those of the file as it is
                (*it)->document->marks()->setNotesStatus({}, false);
            emit self->saved((*it)->document);
        });
    });
}

} // namespace wplus
